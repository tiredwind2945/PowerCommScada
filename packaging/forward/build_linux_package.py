#!/usr/bin/env python3
"""Build a relocatable Linux package from a configured, compiled CMake tree."""
from __future__ import annotations

import argparse
import hashlib
import json
import os
from pathlib import Path
import platform
import re
import shlex
import shutil
import subprocess
import sys
import tarfile
import tempfile
from datetime import datetime, timezone

from deploy import SYSTEM_LIBRARIES, verify_package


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
    dependencies = json.loads((root / "web/forward/package.json").read_text())["dependencies"]
    required = [*SCADA_COMPATIBILITY_INPUTS, "packaging/forward/dependencies.lock.json",
                "server/forward/CMakeLists.txt", "web/forward/package.json",
                "web/forward/package-lock.json", "contracts/forward/management/v1/openapi.json",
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


def validate_build_origin(root: Path, build: Path, release: bool) -> None:
    if Path(cmake_cache(build, "CMAKE_HOME_DIRECTORY")).resolve() != root.resolve():
        raise ValueError("Build directory belongs to a different PowerCommSCADA checkout")
    if cmake_cache(build, "POWERCOMM_PRODUCT_PROFILE") not in ("FORWARD", "SCADA"):
        raise ValueError("Forward packaging requires the FORWARD or SCADA product profile")
    if release and cmake_cache(build, "CMAKE_BUILD_TYPE") != "Release":
        raise ValueError("Release packaging requires a Release CMake build")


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


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, default=Path(".build/delivery-artifacts"))
    parser.add_argument("--framework-dir", type=Path)
    parser.add_argument("--qt-prefix", type=Path)
    parser.add_argument("--release", action="store_true", help="Require clean source and locked dependencies")
    args = parser.parse_args()
    if platform.system() != "Linux":
        parser.error("Linux packages must be built and verified on Linux")
    root = Path(__file__).resolve().parents[2]
    build = args.build_dir.resolve()
    validate_build_origin(root, build, args.release)
    configured_framework_path = cmake_cache(build, "POWERCOMMFRAMEWORK_SOURCE_DIR")
    if not configured_framework_path:
        raise ValueError("Forward packaging requires a Framework source checkout for the exact source provenance gate")
    configured_framework = Path(configured_framework_path).resolve()
    framework = (args.framework_dir or configured_framework).resolve()
    if framework != configured_framework:
        raise ValueError("--framework-dir must match the configured CMake dependency")
    configured_qt = Path(cmake_cache(build, "Qt6_DIR")).parents[2].resolve()
    qt = (args.qt_prefix or configured_qt).resolve()
    if qt != configured_qt:
        raise ValueError("--qt-prefix must match the configured Qt runtime")
    lock = json.loads((root / "packaging/forward/dependencies.lock.json").read_text())
    if args.release:
        validate_committed_product_sources(root)
    directories = {"product": root, "framework": framework}
    sources = {name: source_state(path) for name, path in directories.items()}
    eligible = release_eligibility(lock, sources)
    if args.release and not eligible:
        raise ValueError("Release requires a reviewed releaseBaseline, clean product/Framework sources and the exact Framework lock")
    compatibility = check_product_compatibility(root, framework)
    if args.release:
        # Ignored dist files are not covered by Git cleanliness. Rebuild from the lockfile.
        subprocess.run(["npm", "--prefix", str(root / "web/forward"), "ci"], check=True)
        subprocess.run(["npm", "--prefix", str(root / "web/forward"), "run", "build"], check=True)
    if not (root / "web/forward/dist/client/index.html").is_file():
        raise ValueError("Web bundle missing; run npm --prefix web/forward run build first")
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="powercomm-package-", dir=output) as temporary:
        stage = Path(temporary) / "package"
        subprocess.run(["cmake", "--build", str(build), "--parallel", "2"], check=True)
        subprocess.run(["cmake", "--install", str(build), "--prefix", str(stage), "--component", "Forward"], check=True)
        required = [stage / "bin/powercomm-launch", stage / "bin/powercomm-runtime-probe", stage / "web/index.html"]
        if not all(path.is_file() for path in required):
            raise ValueError("Incomplete installation: integrate packaging/forward/PowerCommPackaging.cmake and rebuild")
        library_dir = stage / "lib"
        library_dir.mkdir(exist_ok=True)
        plugin_dir = stage / "plugins/tls"
        plugin_dir.mkdir(parents=True)
        plugin = qt / "plugins/tls/libqopensslbackend.so"
        if not plugin.is_file():
            raise ValueError(f"Qt OpenSSL TLS plugin missing: {plugin}")
        shutil.copy2(plugin, plugin_dir / plugin.name)
        sqlite_plugin = qt / "plugins/sqldrivers/libqsqlite.so"
        if not sqlite_plugin.is_file():
            raise ValueError(f"Qt SQLite driver missing: {sqlite_plugin}")
        (stage / "plugins/sqldrivers").mkdir(parents=True)
        shutil.copy2(sqlite_plugin, stage / "plugins/sqldrivers/libqsqlite.so")
        origins: dict[str, str] = {}
        pending = [stage / "bin/powercomm-forwarderd", stage / "bin/powercomm-runtime-probe", plugin, sqlite_plugin]
        for binary in pending:
            for name, source in dependencies(binary, qt / "lib").items():
                if name not in SYSTEM_LIBRARIES:
                    copy_library(source, name, library_dir, origins)
        # Qt loads OpenSSL dynamically, so it is absent from the backend's DT_NEEDED.
        ldconfig = command("/sbin/ldconfig", "-p")
        for name in ("libssl.so.3", "libcrypto.so.3"):
            candidate = next((Path(line.split(" => ", 1)[1]) for line in ldconfig.splitlines()
                              if line.strip().startswith(name + " ") and " => " in line), None)
            if candidate is None:
                raise ValueError(f"Required OpenSSL 3 runtime not found: {name}")
            copy_library(candidate, name, library_dir, origins)
            for dependency, source in dependencies(candidate).items():
                if dependency not in SYSTEM_LIBRARIES:
                    copy_library(source, dependency, library_dir, origins)
        env = {"PATH": "/usr/bin:/bin", "LANG": "C.UTF-8", "LD_LIBRARY_PATH": str(library_dir), "QT_PLUGIN_PATH": str(stage / "plugins")}
        runtime = command(str(stage / "bin/powercomm-runtime-probe"), env=env)
        if f"Qt {lock['qtSeries']}." not in runtime:
            raise ValueError(f"Unexpected Qt runtime: {runtime}")
        version = command(str(stage / "bin/powercomm-launch"), "--version", env=env).split()[-1]
        web = json.loads((root / "web/forward/package.json").read_text())
        timestamp = datetime.now(timezone.utc).strftime("%Y%m%dT%H%M%SZ")
        manifest = {
            "schemaVersion": 1,
            "product": "PowerCommForwarder",
            "packageId": f"{version}-{sources['product']['revision'][:12]}-{timestamp}",
            "forwarderVersion": version,
            "buildType": cmake_cache(build, "CMAKE_BUILD_TYPE"),
            "apiVersion": lock["apiVersion"],
            "webVersion": web["version"],
            "webIndexSha256": hashlib.sha256((stage / "web/index.html").read_bytes()).hexdigest(),
            "createdAt": datetime.now(timezone.utc).isoformat(),
            "releaseEligible": eligible,
            "releaseBaseline": lock.get("releaseBaseline"),
            "productProfile": cmake_cache(build, "POWERCOMM_PRODUCT_PROFILE"),
            "compatibility": compatibility,
            "sources": sources,
            "runtimeProbe": runtime,
            "platform": {"system": "Linux", "machine": platform.machine(), "libc": list(platform.libc_ver())},
            "systemLibraries": sorted(SYSTEM_LIBRARIES),
            "bundledLibraries": sorted(origins),
            "files": {},
        }
        for path in sorted(stage.rglob("*")):
            if path.is_symlink():
                raise ValueError(f"Unexpected symlink in installation: {path}")
            if path.is_file():
                manifest["files"][path.relative_to(stage).as_posix()] = {
                    "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                    "size": path.stat().st_size,
                    "executable": bool(path.stat().st_mode & 0o111),
                }
        (stage / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
        verify_package(stage, check_runtime=True)
        assert_unchanged_sources(directories, sources)
        destination = output / f"powercomm-forwarder-{manifest['packageId']}-{platform.machine()}.tar.gz"
        if destination.exists():
            raise ValueError(f"Package already exists: {destination}")
        with tarfile.open(destination, "w:gz") as archive:
            for path in sorted(stage.rglob("*")):
                archive.add(path, arcname=path.relative_to(stage).as_posix(), recursive=False)
        digest = hashlib.sha256(destination.read_bytes()).hexdigest()
        destination.with_suffix(destination.suffix + ".sha256").write_text(f"{digest}  {destination.name}\n")
        print(json.dumps({"package": str(destination), "sha256": digest,
                          "releaseEligible": eligible, "runtime": runtime}, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Package build failed: {error}", file=sys.stderr)
        sys.exit(1)
