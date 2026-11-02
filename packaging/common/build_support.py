"""Shared source, release and Linux dependency checks; no deployment side effects."""
from __future__ import annotations

import hashlib
import json
import os
from pathlib import Path
import re
import shlex
import shutil
import subprocess
import sys

SYSTEM_LIBRARIES = frozenset({
    "libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1",
    "libresolv.so.2", "libutil.so.1", "ld-linux-x86-64.so.2", "ld-linux-aarch64.so.1",
})

SCADA_COMPATIBILITY_INPUTS = (
    "contracts/compatibility/verify_compatibility.py",
    "contracts/compatibility/matrix.json",
)
SCADA_SHARED_WEB_INPUTS = {
    "@powercomm/communication-inputs": (
        "package.json", "browser.js", "index.mjs", "fields.schema.json",
    ),
    "@powercomm/channel-ui": (
        "package.json", "index.jsx", "model.mjs", "style.css",
    ),
    "@powercomm/point-ui": (
        "package.json", "index.jsx", "model.mjs", "style.css",
    ),
    "@powercomm/binding-ui": (
        "package.json", "index.jsx", "model.mjs", "style.css",
    ),
}


def validate_committed_product_sources(root: Path, revision: str = "HEAD") -> None:
    """Require reviewed product inputs in this repository's committed release tree."""
    commit = subprocess.run(["git", "-C", str(root), "cat-file", "-t", revision],
                            capture_output=True, text=True)
    if commit.returncode or commit.stdout.strip() != "commit":
        raise ValueError(f"Product commit {revision} is unavailable")
    dependencies = json.loads((root / "web/package.json").read_text())["dependencies"]
    required = [*SCADA_COMPATIBILITY_INPUTS, "packaging/dependencies/dependencies.lock.json",
                "server/forward/CMakeLists.txt", "web/package.json",
                "web/package-lock.json", "contracts/forward/management/v1/openapi.json",
                "contracts/forward/management/v1/events.schema.json"]
    required.extend(path.relative_to(root).as_posix() for path in
                    (root / "contracts/forward/v1").rglob("*.json"))
    for package, names in SCADA_SHARED_WEB_INPUTS.items():
        if package in dependencies:
            directory = "web/shared/" + package.removeprefix("@powercomm/")
            required.extend(directory + "/" + name for name in names)
    tree = subprocess.check_output(["git", "-C", str(root), "ls-tree", "-r", "-z", revision,
                                    "--", *required])
    present = set()
    for item in tree.split(b"\0"):
        if not item:
            continue
        metadata, name = item.split(b"\t", 1)
        mode, kind, _ = metadata.split()
        if mode in (b"100644", b"100755") and kind == b"blob":
            present.add(os.fsdecode(name))
    missing = [name for name in required if name not in present]
    if missing:
        inspect = shlex.join(["git", "-C", str(root), "ls-tree", "-r", "--name-only", revision])
        raise ValueError(f"Product commit {revision} lacks required release files:\n  "
                         + "\n  ".join(missing)
                         + f"\nInspect without changing the checkout: {inspect}\n"
                         "Working-tree files cannot satisfy the committed release input check.")


def command(*args: str, env: dict | None = None) -> str:
    return subprocess.check_output(args, text=True, env=env, stderr=subprocess.STDOUT).strip()


def source_state(directory: Path) -> dict:
    revision = command("git", "-C", str(directory), "rev-parse", "HEAD")
    status = command("git", "-C", str(directory), "status", "--porcelain")
    diff = subprocess.check_output(["git", "-C", str(directory), "diff", "--binary", "HEAD"])
    fingerprint = hashlib.sha256(diff)
    untracked = subprocess.check_output([
        "git", "-C", str(directory), "ls-files", "--others", "--exclude-standard", "-z"
    ]).split(b"\0")
    for name in sorted(item for item in untracked if item):
        path = directory / os.fsdecode(name)
        fingerprint.update(name)
        if path.is_file() and not path.is_symlink():
            fingerprint.update(path.read_bytes())
    return {"revision": revision, "dirty": bool(status), "workingDiffSha256": fingerprint.hexdigest()}


def cmake_cache(build: Path, key: str) -> str:
    for line in (build / "CMakeCache.txt").read_text().splitlines():
        if line.startswith(key + ":"):
            return line.split("=", 1)[1]
    raise ValueError(f"Missing {key} in CMakeCache.txt")


def assert_unchanged_sources(directories: dict[str, Path], expected: dict) -> None:
    actual = {name: source_state(path) for name, path in directories.items()}
    if actual != expected:
        raise ValueError("Source state changed during packaging; rebuild from a stable checkout")


def check_product_compatibility(root: Path, framework: Path) -> dict:
    checker = root / "contracts/compatibility/verify_compatibility.py"
    if not checker.is_file():
        raise ValueError("Product checkout has no compatibility checker")
    return json.loads(command(sys.executable, str(checker), "--scada-dir", str(root),
                              "--framework-dir", str(framework)))


def release_eligibility(lock: dict, sources: dict) -> bool:
    # A migration snapshot documents inputs but is never a reviewed release lock.
    return (lock.get("releaseBaseline") == "reviewed"
            and sources["framework"]["revision"] == lock["frameworkRevision"]
            and all(not state["dirty"] for state in sources.values()))


def dependencies(binary: Path, library_dir: Path | None = None) -> dict[str, Path]:
    env = os.environ.copy()
    if library_dir:
        env["LD_LIBRARY_PATH"] = str(library_dir)
    output = command("ldd", str(binary), env=env)
    if "not found" in output:
        raise ValueError(f"Unresolved runtime dependency of {binary}:\n{output}")
    return {match[1]: Path(match[2]) for line in output.splitlines()
            if (match := re.match(r"\s*(\S+)\s+=>\s+(/\S+)", line))}


def copy_library(source: Path, name: str, destination: Path, origins: dict) -> None:
    target = destination / name
    if target.exists():
        if hashlib.sha256(target.read_bytes()).digest() != hashlib.sha256(source.read_bytes()).digest():
            raise ValueError(f"Conflicting runtime library: {name}")
        return
    shutil.copy2(source.resolve(), target)
    origins[name] = str(source.resolve())


