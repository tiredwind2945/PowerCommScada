#!/usr/bin/env python3
"""Check the unified build and Forward isolation using the actual CMake target graph."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile


def check_forward_control_options(executable: Path) -> None:
    """Read-only CLI checks must reject opt-ins before opening any journal."""
    help_result = subprocess.run([str(executable), "--help"], capture_output=True, text=True, timeout=10)
    assert help_result.returncode == 0, help_result.stderr
    for option in ("--control-protocol-automatic", "--control-protocol-release"):
        assert option in help_result.stdout, option
    with tempfile.TemporaryDirectory(prefix="powercomm-control-options-") as temporary:
        journal = Path(temporary) / "protocol.sqlite"
        cases = [(["--control-protocol-automatic"], "Automatic, typed and managed direct protocol and release require explicit protocol journal"),
                 (["--control-protocol-release"], "Automatic, typed and managed direct protocol and release require explicit protocol journal"),
                 (["--control-protocol-automatic", "--control-protocol-release"], "Automatic, typed and managed direct protocol and release require explicit protocol journal"),
                 (["--scada-host", "127.0.0.1", "--control-protocol-automatic"], "Automatic, typed and managed direct protocol and release require explicit protocol journal"),
                 (["--scada-host", "127.0.0.1", "--control-protocol-release"], "Automatic, typed and managed direct protocol and release require explicit protocol journal"),
                 (["--control-protocol-journal", str(journal), "--control-protocol-automatic", "--control-protocol-release"], "Protocol control requires managed SCADA mode")]
        for args, diagnostic in cases:
            result = subprocess.run([str(executable), *args], capture_output=True, text=True, timeout=10)
            assert result.returncode == 2, (args, result.returncode, result.stderr)
            assert diagnostic in result.stderr, (args, result.stderr)
            assert not journal.exists(), args


def check_removed_build_inputs(source: Path) -> None:
    """Obsolete selectors/caches must fail before dependency discovery."""
    for value in ("FORWARD", "SCADA", "SCADA_SERVER", "UNSUPPORTED", ""):
        with tempfile.TemporaryDirectory(prefix="powercomm-obsolete-profile-") as temporary:
            result = subprocess.run(["cmake", "-S", str(source), "-B", temporary,
                f"-DPOWERCOMM_PRODUCT_PROFILE={value}"], capture_output=True, text=True, timeout=30)
            assert result.returncode != 0
            assert "POWERCOMM_PRODUCT_PROFILE was removed" in result.stderr, result.stderr
            assert "Could NOT find" not in result.stderr, result.stderr
    with tempfile.TemporaryDirectory(prefix="powercomm-obsolete-cache-") as temporary:
        (Path(temporary) / "CMakeCache.txt").write_text("# Old cache without the unified layout marker\n")
        result = subprocess.run(["cmake", "-S", str(source), "-B", temporary],
                                capture_output=True, text=True, timeout=30)
        assert result.returncode != 0
        assert "Legacy build cache detected" in result.stderr, result.stderr
    presets = json.loads((source / "CMakePresets.json").read_text())
    assert {p["name"] for p in presets["configurePresets"]} == {"linux", "windows"}
    for key in ("buildPresets", "testPresets"):
        assert {p["name"] for p in presets[key]} == {"linux", "windows-debug", "windows-release"}


def check(build: Path, source: Path, configuration: str = "") -> None:
    build, source = build.resolve(), source.resolve()
    reply = build / ".cmake/api/v1/reply"
    indices = list(reply.glob("index-*.json"))
    if not indices:
        # A query written during the first configure is answered on the next one.
        subprocess.run(["cmake", "-S", str(source), "-B", str(build)],
                       check=True, capture_output=True, text=True, timeout=60)
        indices = list(reply.glob("index-*.json"))
    assert indices, "CMake file API did not return a codemodel"
    index = json.loads(max(indices, key=lambda p: p.stat().st_mtime).read_text())
    model_file = index["reply"]["codemodel-v2"]["jsonFile"]
    model = json.loads((reply / model_file).read_text())
    configurations = [c for c in model["configurations"] if not configuration or c["name"] == configuration]
    assert configurations, f"Unknown build configuration: {configuration}"
    for configured in configurations:
        targets = {t["id"]: t for t in configured["targets"]}
        names = {t["name"] for t in targets.values()}
        assert {"powercommforwarder", "powercommscada-server"} <= names
        for name in ("powercommforwarder", "powercommscada-server"):
            target = next(t for t in targets.values() if t["name"] == name)
            product = json.loads((reply / target["jsonFile"]).read_text())
            assert product["type"] == "EXECUTABLE", (name, product["type"])
            artifacts = [build / artifact["path"] for artifact in product.get("artifacts", [])]
            executable = next((artifact for artifact in artifacts if artifact.is_file()), None)
            assert executable is not None, f"Build the executable first: {name} ({configured['name']})"
            links = " ".join(f["fragment"] for f in product["link"]["commandFragments"])
            assert "powercomm_network" in links, (name, "Missing shared Web transport")
            for obsolete in ("Qt6HttpServer", "Qt6WebSockets", "powercommscada_transport_qthttp"):
                assert obsolete not in links, (name, obsolete)
            if name == "powercommforwarder":
                check_forward_control_options(executable.resolve())
        shared = {"powercommscada_" + module for module in (
            "project", "equipment", "identity", "realtime", "alarm", "event",
            "history", "control", "rules", "screens", "diagnostics", "persistence")}
        for target in targets.values():
            forward = target["name"].startswith("powercommforwarder")
            owner = json.loads((reply / target["jsonFile"]).read_text()).get("paths", {}).get("source", "").replace("\\", "/")
            # Integration test executables may deliberately link both products' internals.
            # Keep traversing every dependency of shipping targets, not test-only roots.
            if owner == "tests" or owner.startswith("tests/"):
                continue
            common = owner.startswith("server/") and (
                target["name"] in shared or target["name"].startswith((
                    "powercommscada_persistence_", "powercommscada_integration_")))
            if not forward and not common:
                continue
            pending = [target["id"]]
            visited = set()
            while pending:
                current = pending.pop()
                if current in visited:
                    continue
                visited.add(current)
                metadata = targets[current]
                if forward:
                    assert not metadata["name"].startswith("powercommscada"), (target["name"], metadata["name"])
                else:
                    assert not metadata["name"].startswith(("powercommscada_auxiliary_",
                        "powercommscada_central_", "powercommscada_ems_")), (target["name"], metadata["name"])
                details = json.loads((reply / metadata["jsonFile"]).read_text())
                pending.extend(d["id"] for d in details.get("dependencies", []) if d["id"] in targets)
    check_removed_build_inputs(source)
    print("Unified product: both executables, Forward/shared-business dependency isolation, explicit control CLI prerequisites, and legacy-input rejection passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--source-dir", type=Path, required=True)
    parser.add_argument("--configuration", default="", help="Built configuration for multi-configuration generators")
    args = parser.parse_args()
    check(args.build_dir, args.source_dir, args.configuration)
