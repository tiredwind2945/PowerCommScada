#!/usr/bin/env python3
"""Integrity and component-closure checks for product delivery format 2.

Checksums detect corruption, not the authenticity of an untrusted publisher.
Legacy Forward format 1 is deliberately handled by its original deployment tool.
"""
from __future__ import annotations

import gzip
import hashlib
import json
import math
import os
from pathlib import Path, PurePosixPath
import re
import shutil
import stat
import subprocess
import tarfile
import tempfile


COMPONENTS = frozenset({"Forward", "Scada"})
SYSTEM_LIBRARIES = frozenset({
    "libc.so.6", "libm.so.6", "libpthread.so.0", "libdl.so.2", "librt.so.1",
    "libresolv.so.2", "libutil.so.1", "ld-linux-x86-64.so.2", "ld-linux-aarch64.so.1",
})
MINIMUM_FILES = {
    "Forward": {"bin/powercomm-forwarderd", "bin/powercomm-launch",
                "plugins/sqldrivers/libqsqlite.so", "plugins/tls/libqopensslbackend.so",
                "bin/powercomm-product-runtime-probe"},
    "Scada": {"bin/powercommscada-server", "bin/powercomm-scada-launch",
              "bin/powercommscada-migrate-mysql", "plugins/sqldrivers/libqsqlmysql.so",
              "plugins/tls/libqopensslbackend.so", "bin/powercomm-product-runtime-probe"},
}
for _required in MINIMUM_FILES.values():
    _required.update({"share/powercomm/product/deploy.py", "share/powercomm/product/package.py",
                      "share/powercomm/product/runtime.py"})

EXCLUSIVE_FILES = {
    **{name: component for component, names in MINIMUM_FILES.items()
       for name in names - set.intersection(*MINIMUM_FILES.values())},
    "bin/powercomm-runtime-probe": "Forward",
    "bin/powercommscada-package-capture": "Scada",
    "bin/powercommscada-mcp": "Scada",
    "share/powercommscada/mcp/tools.json": "Scada",
    "share/powercommscada/mcp/codex.example.toml": "Scada",
    "bin/powercommscada-audit-retention": "Scada",
    "share/powercomm/product/templates/powercomm-forwarder.service.in": "Forward",
    "share/powercomm/product/templates/powercomm-scada.service.in": "Scada",
    **{"share/powercomm/ops/" + name: "Scada" for name in
       ("audit_archive.py", "audit_spool.py", "audit_maintenance.py", "audit-event.schema.json", "audit-retention.example.json", "AUDIT_RETENTION.md",
        "audit-maintenance.schema.json", "audit-maintenance.example.json", "audit-archive-query-response.schema.json", "audit-archive-set.schema.json", "audit-archive-set-query-response.schema.json", "powercomm-audit-maintenance.service.example", "powercomm-audit-maintenance.timer.example")},
}
SCADA_LIBRARY = re.compile(r"lib/(?:libQt6HttpServer|libmysqlclient|libmariadb)\.so(?:\.[A-Za-z0-9._-]+)?\Z")


def load_json_object(path: Path) -> dict:
    """Read strict JSON without silently replacing duplicate object members."""
    def object_members(pairs):
        result = {}
        for key, value in pairs:
            if key in result:
                raise ValueError("Duplicate JSON object member")
            result[key] = value
        return result

    def invalid_constant(_value):
        raise ValueError("Non-finite JSON value")

    def finite_float(number):
        value = float(number)
        if not math.isfinite(value):
            raise ValueError("Non-finite JSON value")
        return value

    value = json.loads(Path(path).read_text(encoding="utf-8"),
                       object_pairs_hook=object_members, parse_constant=invalid_constant,
                       parse_float=finite_float)
    if not isinstance(value, dict):
        raise ValueError("JSON document must be an object")
    return value


def safe_relative(name: str) -> PurePosixPath:
    if (not isinstance(name, str) or not name or len(name) > 4096 or "\\" in name
            or any(ord(character) < 32 or ord(character) == 127 for character in name)
            or ":" in name or any(part in {"", ".", ".."} for part in name.split("/"))):
        raise ValueError("Unsafe package path")
    path = PurePosixPath(name)
    if path.is_absolute():
        raise ValueError("Unsafe package path")
    return path


def plain_tree(root: Path) -> list[Path]:
    paths = [root, *root.rglob("*")]
    for path in paths:
        mode = path.lstat().st_mode
        if not (stat.S_ISREG(mode) or stat.S_ISDIR(mode)) or mode & 0o7022:
            raise ValueError("Package requires plain files with safe modes")
    return paths


def selected_components(manifest: dict, components=None) -> set[str]:
    available = manifest.get("components")
    if (not isinstance(available, list) or not available
            or any(not isinstance(item, str) or item not in COMPONENTS for item in available)
            or len(available) != len(set(available))):
        raise ValueError("Invalid package components")
    selected = set(available if components is None else components)
    if not selected or not selected.issubset(available):
        raise ValueError("Selected component is unavailable")
    return selected


def runtime_environment(root: Path) -> dict[str, str]:
    return {"PATH": "/usr/bin:/bin", "LANG": "C.UTF-8",
            "LD_LIBRARY_PATH": str(root / "lib"), "QT_PLUGIN_PATH": str(root / "plugins"),
            "PYTHONDONTWRITEBYTECODE": "1"}


def verify_runtime(root: Path, manifest: dict, selected: set[str]) -> None:
    env = runtime_environment(root)
    selected_files = {name for name, item in manifest["files"].items()
                      if selected.intersection(item["components"])}
    for name in sorted(selected_files):
        path = root / name
        with path.open("rb") as stream:
            magic = stream.read(4)
        library = ".so" in path.name
        if magic != b"\x7fELF":
            if library:
                raise ValueError("Runtime library is not ELF")
            continue
        result = subprocess.run(["ldd", str(path)], env=env, capture_output=True,
                                text=True, check=True, timeout=20)
        if "not found" in result.stdout:
            raise ValueError("Unresolved packaged runtime dependency")
        for line in result.stdout.splitlines():
            match = re.match(r"\s*(\S+)\s+=>\s+(/\S+)", line)
            if not match or match[1] in SYSTEM_LIBRARIES:
                continue
            resolved = Path(match[2]).resolve()
            if not resolved.is_relative_to(root.resolve()):
                raise ValueError("Runtime dependency escaped the package")
            relative = resolved.relative_to(root.resolve()).as_posix()
            if relative not in selected_files:
                raise ValueError("Selected component has an undeclared runtime dependency")
    for component in sorted(selected):
        probe = root / "bin/powercomm-product-runtime-probe"
        subprocess.run([str(probe), "--component", component], env=env, check=True,
                       stdout=subprocess.PIPE, stderr=subprocess.PIPE, timeout=15)
        launcher = root / "bin" / ("powercomm-launch" if component == "Forward"
                                    else "powercomm-scada-launch")
        result = subprocess.run([str(launcher), "--version"], env=env, check=True,
                                capture_output=True, text=True, timeout=15)
        if not result.stdout.strip().endswith(" " + manifest["productVersion"]):
            raise ValueError("Packaged binary version does not match productVersion")


def verify_web_resources(root: Path) -> None:
    """Use the service's resource boundary before accepting a new installation."""
    web = root / "web"
    if (web / "web-build.json").stat().st_size > 256 * 1024:
        raise ValueError("Installed Web manifest is too large")
    manifest = load_json_object(web / "web-build.json")
    if (set(manifest) != {"schemaVersion", "webContractVersion", "hostKind", "modules", "documentRoutes", "assets"}
            or manifest.get("schemaVersion") != "1" or manifest.get("webContractVersion") != "1"
            or manifest.get("hostKind") != "forwardLocal"):
        raise ValueError("Installed Web host or contract mismatch")
    allowed_modules = {"acquisition", "points", "forwarding", "configuration", "communication",
                       "localRuntime", "localLogs", "localQueues", "localStorage"}
    modules = manifest["modules"]
    if (not isinstance(modules, list) or any(not isinstance(item, str) for item in modules)
            or len(modules) != len(set(modules)) or not set(modules).issubset(allowed_modules)):
        raise ValueError("Invalid installed Web modules")
    known_routes = {"/", "/login", "/workspaces", "/acquisition", "/points", "/forwarding",
                    "/communication", "/logs", "/configuration"}
    routes = manifest["documentRoutes"]
    if (not isinstance(routes, list) or not 1 <= len(routes) <= 64
            or any(not isinstance(route, str) for route in routes)
            or len(routes) != len(set(routes)) or not set(routes).issubset(known_routes) or "/" not in routes):
        raise ValueError("Invalid installed Web document routes")
    assets = manifest["assets"]
    if not isinstance(assets, list) or not 1 <= len(assets) <= 2048:
        raise ValueError("Invalid installed Web resources")
    seen, total = set(), 0
    for item in assets:
        if not isinstance(item, dict) or set(item) != {"url", "mimeType", "sha256"}:
            raise ValueError("Invalid installed Web resource")
        url = item["url"]
        if (not isinstance(url, str) or not url.startswith("/") or len(url) > 512 or url in seen
                or any(char in "\\%?#" or ord(char) <= 32 or ord(char) == 127 for char in url)
                or any(part.startswith('.') for part in url[1:].split('/'))):
            raise ValueError("Invalid installed Web resource URL")
        relative = safe_relative(url[1:])
        if str(relative) != "index.html" and not str(relative).startswith("assets/"):
            raise ValueError("Invalid installed Web resource path")
        mime, digest = item["mimeType"], item["sha256"]
        if (not isinstance(mime, str) or not re.fullmatch(r"[A-Za-z0-9.+-]+/[A-Za-z0-9.+-]+(?:; charset=utf-8)?", mime)
                or not isinstance(digest, str) or not re.fullmatch(r"[a-f0-9]{64}", digest)
                or (url == "/index.html" and not mime.startswith("text/html"))):
            raise ValueError("Installed Web resource MIME or digest mismatch")
        size = (web / relative).stat().st_size
        total += size
        if size > 16 * 1024 * 1024 or total > 128 * 1024 * 1024:
            raise ValueError("Installed Web resources exceed service limits")
        if hashlib.sha256((web / relative).read_bytes()).hexdigest() != digest:
            raise ValueError("Installed Web resource MIME or digest mismatch")
        seen.add(url)
    if "/index.html" not in seen:
        raise ValueError("Missing installed Web entry")


def verify_package(root: Path, check_runtime: bool = True, components=None) -> dict:
    root = Path(root).absolute()
    plain_tree(root)
    manifest_path = root / "manifest.json"
    if manifest_path.stat().st_size > 8 * 1024 * 1024:
        raise ValueError("Package manifest is too large")
    manifest = load_json_object(manifest_path)
    if type(manifest.get("schemaVersion")) is not int or manifest.get("schemaVersion") != 2 or manifest.get("product") != "PowerCommSCADA":
        raise ValueError("Unsupported package; legacy format 1 requires the legacy Forward tool")
    if (not isinstance(manifest.get("packageId"), str)
            or not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9._-]{0,127}", manifest["packageId"])):
        raise ValueError("Invalid package ID")
    if (not isinstance(manifest.get("productVersion"), str) or not manifest["productVersion"]
            or len(manifest["productVersion"]) > 128
            or any(ord(char) < 32 or ord(char) == 127 for char in manifest["productVersion"])):
        raise ValueError("Missing product version")
    if (not isinstance(manifest.get("sources"), dict)
            or not {"product", "framework"}.issubset(manifest["sources"])
            or not isinstance(manifest.get("compatibility"), dict)
            or type(manifest.get("releaseEligible")) is not bool):
        raise ValueError("Missing package source or compatibility evidence")
    for source in manifest["sources"].values():
        if (not isinstance(source, dict) or not isinstance(source.get("revision"), str)
                or not re.fullmatch(r"[0-9a-f]{40}", source["revision"])
                or type(source.get("dirty")) is not bool
                or not isinstance(source.get("workingDiffSha256"), str)
                or not re.fullmatch(r"[0-9a-f]{64}", source["workingDiffSha256"])):
            raise ValueError("Invalid package source provenance")
    compatibility = manifest["compatibility"]
    if (not isinstance(compatibility.get("status"), str)
            or compatibility.get("status") not in {"verified", "development-evidence"}
            or type(compatibility.get("releaseCompatibilityVerified")) is not bool
            or compatibility["releaseCompatibilityVerified"] != (compatibility["status"] == "verified")
            or (manifest["releaseEligible"] and (compatibility["status"] != "verified"
                                                or not compatibility["releaseCompatibilityVerified"]))):
        raise ValueError("Invalid package compatibility evidence")
    if "sourceManifestSha256" in manifest and (not isinstance(manifest["sourceManifestSha256"], str)
            or not re.fullmatch(r"[0-9a-f]{64}", manifest["sourceManifestSha256"])):
        raise ValueError("Invalid source manifest digest")
    build = manifest.get("build", {})
    if (not isinstance(build, dict) or type(build.get("layoutVersion")) is not int
            or build.get("layoutVersion") not in {1, 2} or not isinstance(build.get("configuration"), str)
            or build.get("configuration") not in {
            "Debug", "Release", "RelWithDebInfo", "MinSizeRel"}):
        raise ValueError("Unsupported build layout or configuration")
    if manifest["releaseEligible"] and build["configuration"] != "Release":
        raise ValueError("Release eligibility requires Release configuration")
    selected = selected_components(manifest, components)
    if len(manifest["components"]) == 1 and "sourceManifestSha256" not in manifest:
        raise ValueError("Selected installation requires source manifest digest")
    files, required = manifest.get("files"), manifest.get("requiredFiles")
    if not isinstance(files, dict) or not files or not isinstance(required, dict):
        raise ValueError("Missing component file inventory")
    if set(required) != set(manifest["components"]):
        raise ValueError("Required-file inventory differs from package components")
    for name, item in files.items():
        relative = safe_relative(name)
        if build["layoutVersion"] == 2 and name.startswith("web/"):
            raise ValueError("Unified deployment must not contain a second management Web")
        if str(relative) == "manifest.json" or not isinstance(item, dict):
            raise ValueError("Invalid package file inventory")
        owners = item.get("components")
        if (not isinstance(owners, list) or not owners or any(not isinstance(owner, str) for owner in owners)
                or len(owners) != len(set(owners))
                or not set(owners).issubset(manifest["components"])):
            raise ValueError("Invalid component file ownership")
        exclusive = EXCLUSIVE_FILES.get(name, "Forward" if name.startswith("web/") else None)
        if SCADA_LIBRARY.fullmatch(name):
            exclusive = "Scada"
        if exclusive and owners != [exclusive]:
            raise ValueError("Exclusive file belongs to a different component")
        digest, size, executable = item.get("sha256"), item.get("size"), item.get("executable")
        if (not isinstance(digest, str) or not re.fullmatch("[0-9a-f]{64}", digest)
                or type(size) is not int or not 0 <= size <= 512 * 1024 * 1024
                or type(executable) is not bool):
            raise ValueError("Invalid package file metadata")
        path = root / relative
        if not path.is_file() or path.stat().st_size != size:
            raise ValueError("Missing or wrong-size package file")
        if hashlib.sha256(path.read_bytes()).hexdigest() != digest:
            raise ValueError("Package checksum mismatch")
        if bool(path.stat().st_mode & 0o111) != executable:
            raise ValueError("Package executable mode mismatch")
    for component, names in required.items():
        if (not isinstance(names, list) or any(not isinstance(name, str) for name in names)
                or len(names) != len(set(names))
                or not MINIMUM_FILES[component].issubset(names)):
            raise ValueError("Missing minimum component files")
        for name in names:
            safe_relative(name)
            if name not in files or component not in files[name]["components"]:
                raise ValueError("Required file belongs to a different component")
    actual = {path.relative_to(root).as_posix() for path in root.rglob("*") if path.is_file()}
    if actual != set(files) | {"manifest.json"}:
        raise ValueError("Package contains files not covered by its manifest")
    if "webHostContractVersion" in build:
        if build["webHostContractVersion"] != "1":
            raise ValueError("Unsupported Web host contract")
        if build["layoutVersion"] == 1 and "Forward" in manifest["components"]:
            verify_web_resources(root)
    if check_runtime:
        verify_runtime(root, manifest, selected)
    return manifest


def write_package_archive(root: Path, output: Path, manifest: dict, *, epoch: int) -> None:
    """Archive a verified payload without recording build paths, owners or file mtimes."""
    root = root.resolve(strict=True)
    output = output.parent.resolve(strict=True) / output.name
    if output.is_relative_to(root):
        raise ValueError("Write the archive outside the package tree")
    if output.exists() or output.is_symlink():
        raise FileExistsError(output)
    entries = {name: item["executable"] for name, item in manifest["files"].items()}
    entries["manifest.json"] = False
    with tempfile.NamedTemporaryFile(dir=output.parent, prefix=".release-") as staged:
        with gzip.GzipFile(filename="", fileobj=staged, mode="wb", mtime=epoch, compresslevel=6) as compressed:
            with tarfile.open(fileobj=compressed, mode="w|") as archive:
                for name, executable in sorted(entries.items()):
                    with (root / name).open("rb") as source:
                        item = tarfile.TarInfo(name)
                        item.size = os.fstat(source.fileno()).st_size
                        item.mode = 0o755 if executable else 0o644
                        item.mtime = epoch
                        archive.addfile(item, source)
        staged.flush()
        os.fsync(staged.fileno())
        os.link(staged.name, output)


def extract_package(package: Path, destination: Path) -> None:
    package, destination = Path(package), Path(destination)
    if any(destination.iterdir()):
        raise ValueError("Package extraction destination must be empty")
    if package.is_dir():
        plain_tree(package)
        shutil.copytree(package, destination, dirs_exist_ok=True)
        return
    with tarfile.open(package, "r:gz") as archive:
        members = archive.getmembers()
        if len(members) > 20000 or sum(item.size for item in members) > 2 * 1024**3:
            raise ValueError("Package exceeds extraction limits")
        seen = set()
        for item in members:
            relative = safe_relative(item.name)
            if (item.name in seen or not (item.isfile() or item.isdir())
                    or item.mode & 0o7022 or item.size < 0 or item.size > 512 * 1024**2):
                raise ValueError("Unsafe package archive entry")
            seen.add(item.name)
            target = destination / relative
            if item.isdir():
                target.mkdir(parents=True, exist_ok=True, mode=0o755)
            else:
                target.parent.mkdir(parents=True, exist_ok=True, mode=0o755)
                stream = archive.extractfile(item)
                if stream is None:
                    raise ValueError("Unreadable package entry")
                with stream, target.open("xb") as output:
                    shutil.copyfileobj(stream, output)
                target.chmod(0o755 if item.mode & 0o111 else 0o644)
        for path in destination.rglob("*"):
            if path.is_dir():
                path.chmod(0o755)
