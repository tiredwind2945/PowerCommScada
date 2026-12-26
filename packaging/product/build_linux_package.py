#!/usr/bin/env python3
"""Build one component-selectable Linux development/release candidate archive."""
from __future__ import annotations

import argparse
from datetime import datetime, timezone
import hashlib
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys
import tempfile

from package import verify_package, write_package_archive
from compatibility import compatibility_evidence
import pdf_runtime


sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "common"))
import build_support

COMPONENTS = ("Forward", "Scada")


def package_time() -> datetime:
    value = os.environ.get("SOURCE_DATE_EPOCH")
    if value is None:
        return datetime.now(timezone.utc)
    if not value.isascii() or not value.isdecimal() or len(value) > 10 or int(value) > 0xffffffff:
        raise ValueError("SOURCE_DATE_EPOCH must be a nonnegative integer in the gzip timestamp range")
    return datetime.fromtimestamp(int(value), timezone.utc)


def write_installer_sha256(installer: Path) -> str:
    """Create a non-overwriting checksum sidecar for the completed installer."""
    digest = hashlib.sha256()
    with Path(installer).open('rb') as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b''):
            digest.update(block)
    value = digest.hexdigest()
    sidecar = Path(installer).with_suffix(Path(installer).suffix + '.sha256')
    with sidecar.open('x', encoding='ascii') as stream:
        stream.write(f'{value}  {Path(installer).name}\n')
    return value


def release_eligibility(lock: dict, sources: dict, configuration: str,
                        release_requested: bool, development_evidence: bool) -> bool:
    # A normal development package has not completed the forced release rebuild
    # and committed-input gates, even if its source revisions match a release lock.
    return (release_requested and not development_evidence and configuration == "Release"
            and build_support.release_eligibility(lock, sources))


def validate_framework_working_input(lock: dict, state: dict) -> None:
    """A development lock may pin an uncommitted, reproducible Framework patch."""
    expected = lock.get("frameworkWorkingDiffSha256")
    if expected is None:
        return
    if (not isinstance(expected, str) or len(expected) != 64
            or any(char not in "0123456789abcdef" for char in expected)
            or state.get("revision") != lock.get("frameworkRevision")
            or state.get("workingDiffSha256") != expected):
        raise ValueError("Framework working input does not match the locked development patch")


def validate_build_origin(root: Path, build: Path, release: bool = False) -> None:
    if Path(build_support.cmake_cache(build, "CMAKE_HOME_DIRECTORY")).resolve() != root.resolve():
        raise ValueError("Build directory belongs to another product checkout")
    cache = (build / "CMakeCache.txt").read_text()
    if any(line.startswith("POWERCOMM_PRODUCT_PROFILE:") for line in cache.splitlines()):
        raise ValueError("Legacy product profile cache: configure a fresh unified build directory")
    if build_support.cmake_cache(build, "POWERCOMM_BUILD_LAYOUT_VERSION") != "1":
        raise ValueError("Unified build layout version 1 is required")
    if release and build_support.cmake_cache(build, "CMAKE_BUILD_TYPE") != "Release":
        raise ValueError("Release packaging requires a Release build")


def validate_committed_sources(root: Path) -> None:
    build_support.validate_committed_product_sources(root)
    required = ["CMakeLists.txt", "CMakePresets.json", "server/CMakeLists.txt"]
    # Every non-ignored implementation input in the unified product must belong
    # to the reviewed commit, including host registries, workers and build tools.
    inputs = subprocess.check_output(["git", "-C", str(root), "ls-files", "--cached",
        "--others", "--exclude-standard", "-z", "--", "server", "web", "contracts",
        "packaging", "tools", "config", "install/bin/install.py"])
    required.extend(name for name in inputs.decode().split("\0") if name)
    for name in required:
        result = subprocess.run(["git", "-C", str(root), "cat-file", "-e", f"HEAD:{name}"],
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        if result.returncode:
            raise ValueError(f"Unified release input is not committed: {name}")


def plugin_path(root: Path, build: Path, qt: Path, filename: str) -> Path:
    candidates = [qt / "plugins/sqldrivers" / filename]
    try:
        configured = build_support.cmake_cache(build, "POWERCOMMSCADA_QT_SQL_PLUGIN_PATH")
        if configured:
            candidates.insert(0, Path(configured) / "sqldrivers" / filename)
    except ValueError:
        pass
    for candidate in candidates:
        if candidate.is_file():
            return candidate.resolve()
    raise ValueError(f"Missing Qt SQL driver {filename}; configure POWERCOMMSCADA_QT_SQL_PLUGIN_PATH")


def stage_payload(root: Path, build: Path, qt: Path, stage: Path) -> tuple[dict, dict]:
    owners: dict[str, set[str]] = {}
    origins: dict[str, str] = {}
    library_dir = stage / "lib"
    library_dir.mkdir(parents=True)

    def materialize(source: Path, relative: str, component: str):
        target = stage / relative
        target.parent.mkdir(parents=True, exist_ok=True)
        if target.exists():
            if target.read_bytes() != source.read_bytes():
                raise ValueError(f"Components disagree on file: {relative}")
        else:
            shutil.copy2(source.resolve(), target)
        owners.setdefault(relative, set()).add(component)

    ldconfig = build_support.command("/sbin/ldconfig", "-p")
    for component in COMPONENTS:
        with tempfile.TemporaryDirectory(prefix="powercomm-component-") as temporary:
            installed = Path(temporary)
            subprocess.run(["cmake", "--install", str(build), "--prefix", str(installed),
                            "--component", component], check=True, stdout=subprocess.DEVNULL)
            for path in sorted(installed.rglob("*")):
                if path.is_symlink():
                    raise ValueError("Component installation contains a symlink")
                if path.is_file():
                    materialize(path, path.relative_to(installed).as_posix(), component)
        plugins = [(qt / "plugins/tls/libqopensslbackend.so", "plugins/tls/libqopensslbackend.so"),
                   (plugin_path(root, build, qt, "libqsqlite.so" if component == "Forward" else "libqsqlmysql.so"),
                    "plugins/sqldrivers/" + ("libqsqlite.so" if component == "Forward" else "libqsqlmysql.so"))]
        for source, relative in plugins:
            if not source.is_file():
                raise ValueError(f"Missing Qt plugin: {relative}")
            materialize(source, relative, component)
        binaries = [stage / name for name, value in owners.items() if component in value
                    and (stage / name).read_bytes()[:4] == b"\x7fELF"]
        for binary in binaries:
            for name, source in build_support.dependencies(binary, qt / "lib").items():
                if name.startswith(("libQt6HttpServer.so", "libQt6WebSockets.so", "libboost_system.so")):
                    raise ValueError(f"Unexpected Web transport runtime dependency: {name}")
                if name not in build_support.SYSTEM_LIBRARIES:
                    build_support.copy_library(source, name, library_dir, origins)
                    owners.setdefault("lib/" + name, set()).add(component)
        # The Qt TLS backend resolves OpenSSL dynamically, outside DT_NEEDED.
        for name in ("libssl.so.3", "libcrypto.so.3"):
            source = next((Path(line.split(" => ", 1)[1]) for line in ldconfig.splitlines()
                           if line.strip().startswith(name + " ") and " => " in line), None)
            if source is None:
                raise ValueError(f"Required OpenSSL 3 library missing: {name}")
            build_support.copy_library(source, name, library_dir, origins)
            owners.setdefault("lib/" + name, set()).add(component)
            for dependency, dependency_source in build_support.dependencies(source).items():
                if dependency not in build_support.SYSTEM_LIBRARIES:
                    build_support.copy_library(dependency_source, dependency, library_dir, origins)
                    owners.setdefault("lib/" + dependency, set()).add(component)
    pdf_runtime.collect_payload(root, build, materialize)
    return owners, origins


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--output-dir", type=Path, default=Path(".build/delivery-artifacts"))
    parser.add_argument("--framework-dir", type=Path)
    parser.add_argument("--qt-prefix", type=Path)
    parser.add_argument("--parallel", type=int, default=2)
    parser.add_argument("--release", action="store_true")
    parser.add_argument("--development-evidence", action="store_true",
                        help="Record unverified current inputs instead of claiming release-lock compatibility")
    args = parser.parse_args(argv)
    if platform.system() != "Linux":
        parser.error("Linux packages must be built and verified on Linux")
    if args.release and args.development_evidence:
        parser.error("--development-evidence cannot be used with --release")
    # Temporary review policy: human login sessions do not time out. A formal
    # product release must first replace and review that policy explicitly.
    if args.release:
        parser.error("Formal release blocked: review and replace the pre-release non-expiring login policy")
    source_time = package_time() if "SOURCE_DATE_EPOCH" in os.environ else None
    root = Path(__file__).resolve().parents[2]
    build = args.build_dir.resolve()
    validate_build_origin(root, build, args.release)
    configured_framework = build_support.cmake_cache(build, "POWERCOMMFRAMEWORK_SOURCE_DIR")
    if not configured_framework:
        raise ValueError("Exact Framework source checkout is required for package provenance")
    framework = Path(configured_framework).resolve()
    if args.framework_dir and args.framework_dir.resolve() != framework:
        raise ValueError("--framework-dir does not match CMake")
    qt = Path(build_support.cmake_cache(build, "Qt6_DIR")).parents[2].resolve()
    if args.qt_prefix and args.qt_prefix.resolve() != qt:
        raise ValueError("--qt-prefix does not match CMake")
    lock = json.loads((root / "packaging/dependencies/dependencies.lock.json").read_text())
    if args.release:
        validate_committed_sources(root)
    directories = {"product": root, "framework": framework}
    sources = {name: build_support.source_state(path) for name, path in directories.items()}
    validate_framework_working_input(lock, sources["framework"])
    eligible = release_eligibility(lock, sources, build_support.cmake_cache(build, "CMAKE_BUILD_TYPE"),
                                   args.release, args.development_evidence)
    if args.release and not eligible:
        raise ValueError("Release requires reviewed baseline, clean sources and exact Framework lock")
    compatibility = compatibility_evidence(root, framework, allow_development=args.development_evidence)
    if args.release:
        subprocess.run(["npm", "--prefix", str(root / "web"), "ci"], check=True)
        # Force one complete rebuild of the platform Web; ignored output cannot bypass
        # a release rebuild merely by carrying a newer timestamp.
        (build / "web/build.stamp").unlink(missing_ok=True)
    output = args.output_dir.resolve()
    output.mkdir(parents=True, exist_ok=True)
    subprocess.run(["cmake", "--build", str(build), "--parallel", str(args.parallel)], check=True)
    subprocess.run(["node", str(root / "web/scripts/verify-host-builds.mjs"),
                    str(build / "web")], check=True)
    with tempfile.TemporaryDirectory(prefix="powercomm-product-", dir=output) as temporary:
        stage = Path(temporary) / "payload"
        owners, origins = stage_payload(root, build, qt, stage)
        # The developer's umask may permit group writes; delivery payloads do not.
        for path in [stage, *stage.rglob("*")]:
            if path.is_symlink():
                raise ValueError("Package staging contains a symlink")
            path.chmod(0o755 if path.is_dir() or path.stat().st_mode & 0o111 else 0o644)
        environment = {"PATH": "/usr/bin:/bin", "LANG": "C.UTF-8",
                       "LD_LIBRARY_PATH": str(stage / "lib"), "QT_PLUGIN_PATH": str(stage / "plugins")}
        versions = {component: build_support.command(str(stage / "bin" / executable), "--version", env=environment).split()[-1]
                    for component, executable in (("Forward", "powercomm-forwarderd"), ("Scada", "powercommscada-server"))}
        if len(set(versions.values())) != 1:
            raise ValueError("Forward and SCADA component versions differ")
        runtime = {component: build_support.command(str(stage / "bin/powercomm-product-runtime-probe"),
                                            "--component", component, env=environment) for component in COMPONENTS}
        pdf_environment = Path(temporary) / 'pdf-check-environment'
        pdf_runtime.prepare(stage, pdf_environment)
        pdf_probe = json.loads((pdf_environment / pdf_runtime.MARKER).read_text())
        shutil.rmtree(pdf_environment)
        runtime['Scada'] += '; offline PDF parser and OCR models ready'
        if any(f"Qt {lock['qtSeries']}." not in report for report in runtime.values()):
            raise ValueError("Packaged Qt runtime does not match the locked series")
        created = source_time or package_time()
        timestamp = created.strftime("%Y%m%dT%H%M%SZ")
        required = {
            "Forward": ["bin/powercomm-forwarderd", "bin/powercomm-launch", "bin/powercomm-runtime-probe",
                        "bin/powercomm-product-runtime-probe", "plugins/sqldrivers/libqsqlite.so",
                        "plugins/tls/libqopensslbackend.so"],
            "Scada": ["bin/powercommscada-mcp", "share/powercommscada/mcp/tools.json",
                      "share/powercommscada/mcp/codex.example.toml", "bin/powercommscada-server", "bin/powercomm-scada-launch", "bin/powercomm-product-runtime-probe",
                      "bin/powercommscada-migrate-mysql", "bin/powercommscada-package-capture", "bin/powercommscada-audit-retention",
                      "plugins/sqldrivers/libqsqlmysql.so", "plugins/tls/libqopensslbackend.so"],
        }
        for names in required.values():
            names.extend("share/powercomm/product/" + name for name in (
                "web-transport.txt", "deploy.py", "package.py", "runtime.py", "release_update.py", "instance_backup.py", "instance_storage.py", "instance_tasks.py",
                "instance_host.py", "instance_maintenance.py", "instance_generation.py", "instance_restore.py"))
        required["Scada"].extend("share/powercomm/product/" + name for name in
                                 ("ONE-CLICK.md", "prepare_mysql.py", "managed_mysql.py", "installer.py", "database_permissions.py"))
        required["Scada"].append("install/bin/install.py")
        required['Scada'].extend(str(path) for path in (
            Path('share/powercomm/product/pdf_runtime.py'), Path('share/powercomm/product/pdf_permissions.py'), pdf_runtime.WORKER,
            pdf_runtime.PAYLOAD / 'requirements.lock', pdf_runtime.PAYLOAD / 'wheels.json'))
        required["Scada"].extend("share/powercomm/ops/" + name for name in
                                 ("audit_archive.py", "audit_spool.py", "audit_maintenance.py", "audit-event.schema.json", "audit-retention.example.json", "AUDIT_RETENTION.md",
                                  "audit-maintenance.schema.json", "audit-maintenance.example.json", "audit-archive-query-response.schema.json", "audit-archive-set.schema.json", "audit-archive-set-query-response.schema.json", "powercomm-audit-maintenance.service.example", "powercomm-audit-maintenance.timer.example"))
        web = json.loads((root / "web/package.json").read_text())
        manifest = {
            "schemaVersion": 2, "product": "PowerCommSCADA", "productVersion": versions["Scada"],
            "packageId": f"{versions['Scada']}-{sources['product']['revision'][:12]}-{timestamp}",
            "build": {"layoutVersion": 2, "webHostContractVersion": "1", "configuration": build_support.cmake_cache(build, "CMAKE_BUILD_TYPE")},
            "components": list(COMPONENTS), "requiredFiles": required,
            "forwarderVersion": versions["Forward"], "scadaVersion": versions["Scada"],
            "apiVersion": lock["apiVersion"], "webVersion": web["version"],
            "webIndexSha256": hashlib.sha256((build / "web/scada/index.html").read_bytes()).hexdigest(),
            "createdAt": created.isoformat(), "releaseEligible": eligible,
            "releaseBaseline": lock.get("releaseBaseline"), "compatibility": compatibility,
            "sources": sources, "runtimeProbe": runtime,
            "platform": {"system": "Linux", "machine": platform.machine(), "libc": list(platform.libc_ver())},
            "systemLibraries": sorted(build_support.SYSTEM_LIBRARIES), "bundledLibraries": sorted(origins), "files": {},
        }
        for name, components in sorted(owners.items()):
            path = stage / name
            manifest["files"][name] = {"sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
                                       "size": path.stat().st_size, "executable": bool(path.stat().st_mode & 0o111),
                                       "components": sorted(components)}
        (stage / "manifest.json").write_text(json.dumps(manifest, ensure_ascii=False, indent=2) + "\n")
        (stage / "manifest.json").chmod(0o644)
        verify_package(stage, check_runtime=True)
        build_support.assert_unchanged_sources(directories, sources)
        destination = output / f"powercommscada-{manifest['packageId']}-{platform.machine()}.tar.gz"
        write_package_archive(stage, destination, manifest, epoch=int(created.timestamp()))
        digest = hashlib.sha256(destination.read_bytes()).hexdigest()
        destination.with_suffix(destination.suffix + ".sha256").write_text(f"{digest}  {destination.name}\n")
        from build_bundle import build_bundle
        installer = output / f"powercommscada-installer-{manifest['packageId']}-{platform.machine()}.pyz"
        build_bundle(destination, installer)
        installer_digest = write_installer_sha256(installer)
        build_support.assert_unchanged_sources(directories, sources)
        print(json.dumps({"package": str(destination), "sha256": digest, "installer": str(installer), "installerSha256": installer_digest, "releaseEligible": eligible,
                          "components": list(COMPONENTS), "runtime": runtime, "pdfRuntime": pdf_probe}, ensure_ascii=False))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        print(f"Unified package build failed: {error}", file=sys.stderr)
        sys.exit(1)
