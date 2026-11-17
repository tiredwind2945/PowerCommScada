#!/usr/bin/env python3
"""Validate the selected SCADA/Forward/Framework source and contract combination.

This is a structural release prerequisite, not evidence of runtime interoperability.
The single product release gate additionally requires clean product and exact Framework inputs.
"""
from __future__ import annotations

import argparse
import hashlib
import json
from pathlib import Path
import re
import sys


def load(path: Path) -> dict:
    value = json.loads(path.read_text(encoding="utf-8"))
    if not isinstance(value, dict):
        raise ValueError(f"Expected JSON object: {path.name}")
    return value


def bundle_digest(root: Path, paths: list[Path]) -> str:
    if not paths:
        raise ValueError("Compatibility bundle is empty")
    digest = hashlib.sha256()
    for path in sorted(paths):
        if path.is_symlink() or not path.is_file():
            raise ValueError(f"Compatibility input must be a regular file: {path.name}")
        relative = path.relative_to(root).as_posix().encode("utf-8")
        digest.update(relative + b"\0" + path.read_bytes() + b"\0")
    return digest.hexdigest()


def digests(scada: Path) -> dict:
    contracts = scada / "contracts/forward/v1"
    shared = scada / "web/shared/communication-inputs"
    channel_ui = scada / "web/shared/channel-ui"
    point_ui = scada / "web/shared/point-ui"
    binding_ui = scada / "web/shared/binding-ui"
    return {
        "sharedChannelUiSha256": bundle_digest(channel_ui, [channel_ui / name for name in ("package.json", "index.jsx", "model.mjs", "style.css")]),
        "sharedPointUiSha256": bundle_digest(point_ui, [point_ui / name for name in ("package.json", "index.jsx", "model.mjs", "style.css")]),
        "sharedBindingUiSha256": bundle_digest(binding_ui, [binding_ui / name for name in ("package.json", "index.jsx", "model.mjs", "style.css")]),
        "forwardContractSha256": bundle_digest(contracts, list(contracts.rglob("*.json"))),
        "sharedWebSha256": bundle_digest(shared, [shared / name for name in
            ("package.json", "browser.js", "index.mjs", "fields.schema.json")]),
    }


def project_version(path: Path, name: str) -> str:
    match = re.search(r"project\(\s*" + re.escape(name) + r"\s+VERSION\s+([0-9.]+)",
                      path.read_text(encoding="utf-8"), re.IGNORECASE)
    if not match:
        raise ValueError(f"Missing version declaration for {name}")
    return match[1]


def require_equal(label: str, actual, expected) -> None:
    if actual != expected:
        raise ValueError(f"{label} mismatch: expected {expected!r}, found {actual!r}")


def verify(scada: Path, framework: Path) -> dict:
    matrix = load(scada / "contracts/compatibility/matrix.json")
    require_equal("matrix schema", matrix.get("schemaVersion"), 1)
    selection = load(scada / "packaging/dependencies/dependencies.lock.json").get("compatibility")
    if not isinstance(selection, dict):
        raise ValueError("Forward dependency lock has no compatibility selection")
    rows = [row for row in matrix.get("combinations", []) if row.get("id") == selection.get("matrixId")]
    if len(rows) != 1:
        raise ValueError("Unknown or ambiguous compatibility matrix row")
    row = rows[0]
    require_equal("upgrade policy", row.get("upgradePolicy"), "matched-release")
    for key, path, name in [
        ("scadaVersion", scada / "CMakeLists.txt", "PowerCommSCADA"),
        ("forwarderVersion", scada / "CMakeLists.txt", "PowerCommSCADA"),
        ("frameworkAppVersion", framework / "app/CMakeLists.txt", "PowerCommApp"),
    ]:
        require_equal(key, project_version(path, name), row[key])
    if "frameworkCoreVersion" in row:
        require_equal("frameworkCoreVersion", project_version(framework / "core/CMakeLists.txt", "PowerCommCore"), row["frameworkCoreVersion"])
    model = (framework / "app/include/powercomm/app/model/projectmodel.h").read_text(encoding="utf-8")
    match = re.search(r"quint32\s+schemaVersion\s*=\s*(\d+)\s*;", model)
    if not match:
        raise ValueError("Framework model schema declaration not found")
    require_equal("Framework model schema", int(match[1]), row["modelSchemaVersion"])
    prepare = load(scada / "contracts/forward/v1/prepare-config.schema.json")["properties"]
    require_equal("wire protocol", prepare["protocolVersion"]["const"], row["protocolVersion"])
    require_equal("wire schema", prepare["schemaVersion"]["const"], row["messageSchemaVersion"])
    model_declaration = prepare["modelSchemaVersion"]
    model_versions = model_declaration.get("enum", [model_declaration.get("const")])
    if not isinstance(model_versions, list) or row["modelSchemaVersion"] not in model_versions:
        raise ValueError("publication model does not include the baseline schema")
    shared = scada / "web/shared/communication-inputs"
    package = load(shared / "package.json")
    require_equal("shared Web package", package["name"], "@powercomm/communication-inputs")
    require_equal("shared Web version", package["version"], row["sharedWebVersion"])
    # A local versioned package is a build input; runtime never accesses the other checkout.
    dependency = load(scada / "web/package.json")["dependencies"].get(package["name"], "")
    if not dependency.startswith("file:"):
        raise ValueError("Shared Web contract must select the reviewed local package")
    if (scada / "web" / dependency[5:]).resolve() != shared.resolve():
        raise ValueError("Shared Web dependency does not point to the selected SCADA checkout")
    channel_ui = scada / "web/shared/channel-ui"
    ui_package = load(channel_ui / "package.json")
    require_equal("shared channel UI package", ui_package["name"], "@powercomm/channel-ui")
    require_equal("shared channel UI version", ui_package["version"], row["sharedChannelUiVersion"])
    ui_dependency = load(scada / "web/package.json")["dependencies"].get(ui_package["name"], "")
    if not ui_dependency.startswith("file:") or (scada / "web" / ui_dependency[5:]).resolve() != channel_ui.resolve():
        raise ValueError("Shared channel UI dependency does not point to the selected SCADA checkout")
    require_equal("lock shared channel UI version", selection.get("sharedChannelUiVersion"), row["sharedChannelUiVersion"])
    point_ui = scada / "web/shared/point-ui"
    point_package = load(point_ui / "package.json")
    require_equal("shared point UI package", point_package["name"], "@powercomm/point-ui")
    require_equal("shared point UI version", point_package["version"], row["sharedPointUiVersion"])
    point_dependency = load(scada / "web/package.json")["dependencies"].get(point_package["name"], "")
    if not point_dependency.startswith("file:") or (scada / "web" / point_dependency[5:]).resolve() != point_ui.resolve():
        raise ValueError("Shared point UI dependency does not point to the selected SCADA checkout")
    require_equal("lock shared point UI version", selection.get("sharedPointUiVersion"), row["sharedPointUiVersion"])
    binding_ui = scada / "web/shared/binding-ui"
    binding_package = load(binding_ui / "package.json")
    require_equal("shared binding UI package", binding_package["name"], "@powercomm/binding-ui")
    require_equal("shared binding UI version", binding_package["version"], row["sharedBindingUiVersion"])
    binding_dependency = load(scada / "web/package.json")["dependencies"].get(binding_package["name"], "")
    if not binding_dependency.startswith("file:") or (scada / "web" / binding_dependency[5:]).resolve() != binding_ui.resolve():
        raise ValueError("Shared binding UI dependency does not point to the selected SCADA checkout")
    require_equal("lock shared binding UI version", selection.get("sharedBindingUiVersion"), row["sharedBindingUiVersion"])
    require_equal("point UI binding peer version", point_package.get("peerDependencies", {}).get("@powercomm/binding-ui"), row["sharedBindingUiVersion"])
    actual_digests = digests(scada)
    for name, value in actual_digests.items():
        require_equal(name, value, selection.get(name))
    require_equal("lock shared Web version", selection.get("sharedWebVersion"), row["sharedWebVersion"])
    return {"matrixId": row["id"], "protocolVersion": row["protocolVersion"],
            "messageSchemaVersion": row["messageSchemaVersion"], "modelSchemaVersion": row["modelSchemaVersion"],
            "sharedChannelUiVersion": row["sharedChannelUiVersion"],
            "sharedPointUiVersion": row["sharedPointUiVersion"],
            "sharedBindingUiVersion": row["sharedBindingUiVersion"],
            "sharedWebVersion": row["sharedWebVersion"], "upgradePolicy": row["upgradePolicy"],
            "requiresExplicitAuthorityMigration": row["requiresExplicitAuthorityMigration"],
            **actual_digests}


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--scada-dir", type=Path, default=Path(__file__).resolve().parents[2])
    parser.add_argument("--framework-dir", type=Path)
    parser.add_argument("--print-digests", action="store_true", help="Print candidate digests for explicit review; does not approve compatibility")
    args = parser.parse_args()
    scada = args.scada_dir.resolve()
    if args.print_digests:
        result = digests(scada)
    else:
        if not args.framework_dir:
            parser.error("--framework-dir is required for verification")
        result = verify(scada, args.framework_dir.resolve())
    print(json.dumps(result, ensure_ascii=False, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except (OSError, ValueError, KeyError, TypeError) as error:
        print(f"Compatibility check failed: {error}", file=sys.stderr)
        sys.exit(1)
