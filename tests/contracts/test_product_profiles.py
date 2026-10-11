#!/usr/bin/env python3
"""Check actual configured product target closures, not a second module list."""
import argparse
import json
from pathlib import Path
import subprocess
import tempfile


def check(build: Path, source: Path, profile: str) -> None:
    reply = build / ".cmake/api/v1/reply"
    indices = list(reply.glob("index-*.json"))
    if not indices:
        # A query written during the first configure is answered on the next
        # configure. Reuse the existing cache, without changing its profile.
        subprocess.run(["cmake", "-S", str(source.resolve()), "-B", str(build.resolve())],
                       check=True, capture_output=True, text=True, timeout=60)
        indices = list(reply.glob("index-*.json"))
    index = json.loads(max(indices, key=lambda p: p.stat().st_mtime).read_text())
    model_file = index["reply"]["codemodel-v2"]["jsonFile"]
    model = json.loads((reply / model_file).read_text())
    for configuration in model["configurations"]:
        targets = {t["id"]: t for t in configuration["targets"]}
        names = {t["name"] for t in targets.values()}
        if profile == "FORWARD":
            assert "powercommforwarder" in names
            assert not any(name.startswith("powercommscada_") or name == "powercommscada-server" for name in names), names
        else:
            assert profile == "SCADA", profile
            assert {"powercommforwarder", "powercommscada-server"} <= names
        for target in targets.values():
            if not target["name"].startswith("powercommforwarder"):
                continue
            pending = [target["id"]]
            visited = set()
            while pending:
                current = pending.pop()
                if current in visited:
                    continue
                visited.add(current)
                metadata = targets[current]
                assert not metadata["name"].startswith("powercommscada"), (target["name"], metadata["name"])
                details = json.loads((reply / metadata["jsonFile"]).read_text())
                pending.extend(d["id"] for d in details.get("dependencies", []) if d["id"] in targets)
    # Invalid profiles must fail before selecting dependencies or touching services.
    for invalid_profile in ("SCADA_SERVER", "UNSUPPORTED"):
        with tempfile.TemporaryDirectory(prefix="powercomm-invalid-profile-") as temporary:
            result = subprocess.run(["cmake", "-S", str(source), "-B", temporary,
                f"-DPOWERCOMM_PRODUCT_PROFILE={invalid_profile}"], capture_output=True, text=True, timeout=30)
            assert result.returncode != 0
            assert "Unknown POWERCOMM_PRODUCT_PROFILE" in result.stderr, result.stderr
    print(f"{profile}: target dependency closure and invalid-profile rejection passed")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--build-dir", type=Path, required=True)
    parser.add_argument("--source-dir", type=Path, required=True)
    parser.add_argument("--profile", choices=["FORWARD", "SCADA"], required=True)
    args = parser.parse_args()
    check(args.build_dir, args.source_dir, args.profile)
