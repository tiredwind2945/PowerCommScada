#!/usr/bin/env python3
"""Explicit development evidence without changing the strict compatibility gate."""
from __future__ import annotations

import importlib.util
from pathlib import Path
import re


_CHECKER_PATH = Path(__file__).resolve().parents[2] / "contracts/compatibility/verify_compatibility.py"
_SPEC = importlib.util.spec_from_file_location("_powercomm_strict_compatibility", _CHECKER_PATH)
_CHECKER = importlib.util.module_from_spec(_SPEC)
_SPEC.loader.exec_module(_CHECKER)

_SHARED = {
    "communication-inputs": "sharedWebVersion",
    "channel-ui": "sharedChannelUiVersion",
    "point-ui": "sharedPointUiVersion",
    "binding-ui": "sharedBindingUiVersion",
}
_DIGESTS = {
    "forwardContractSha256", "sharedWebSha256", "sharedChannelUiSha256",
    "sharedPointUiSha256", "sharedBindingUiSha256",
}
# Only reviewed-value comparisons can become development evidence. Malformed
# declarations, unknown matrix selections and local dependency errors remain fatal.
_COMPARISONS = {
    "scadaVersion", "forwarderVersion", "frameworkAppVersion", "Framework model schema",
    "publication model", "shared Web version", "shared channel UI version",
    "shared point UI version", "shared binding UI version", "lock shared Web version",
    "lock shared channel UI version", "lock shared point UI version",
    "lock shared binding UI version", "point UI binding peer version", *_DIGESTS,
}


def _version(value, label: str) -> str:
    if not isinstance(value, str) or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", value):
        raise ValueError("Invalid " + label + " version declaration")
    return value


def _development_observations(root: Path, framework: Path) -> tuple[dict, dict, dict, dict]:
    matrix = _CHECKER.load(root / "contracts/compatibility/matrix.json")
    if type(matrix.get("schemaVersion")) is not int or matrix["schemaVersion"] != 1:
        raise ValueError("Unsupported compatibility matrix schema")
    selection = _CHECKER.load(root / "packaging/dependencies/dependencies.lock.json").get("compatibility")
    if not isinstance(selection, dict) or not isinstance(selection.get("matrixId"), str):
        raise ValueError("Missing locked compatibility selection")
    rows = matrix.get("combinations")
    if not isinstance(rows, list) or any(not isinstance(row, dict) for row in rows):
        raise ValueError("Invalid compatibility matrix combinations")
    matched = [row for row in rows if row.get("id") == selection["matrixId"]]
    if len(matched) != 1:
        raise ValueError("Unknown or ambiguous compatibility matrix selection")
    row = matched[0]
    if row.get("upgradePolicy") != "matched-release" or type(row.get("requiresExplicitAuthorityMigration")) is not bool:
        raise ValueError("Invalid compatibility upgrade policy")
    observed = {}
    for name, path, project in (
            ("scadaVersion", root / "CMakeLists.txt", "PowerCommSCADA"),
            ("forwarderVersion", root / "CMakeLists.txt", "PowerCommSCADA"),
            ("frameworkAppVersion", framework / "app/CMakeLists.txt", "PowerCommApp")):
        observed[name] = _version(_CHECKER.project_version(path, project), name)
        _version(row.get(name), "locked " + name)
    model = (framework / "app/include/powercomm/app/model/projectmodel.h").read_text(encoding="utf-8")
    match = re.search(r"quint32\s+schemaVersion\s*=\s*(\d+)\s*;", model)
    if not match or int(match[1]) <= 0:
        raise ValueError("Missing or invalid Framework model schema declaration")
    observed["modelSchemaVersion"] = int(match[1])
    properties = _CHECKER.load(root / "contracts/forward/v1/prepare-config.schema.json").get("properties")
    if not isinstance(properties, dict):
        raise ValueError("Missing PrepareConfig properties")
    for name, expected in (("protocolVersion", "1"), ("schemaVersion", 1)):
        declaration = properties.get(name)
        value = declaration.get("const") if isinstance(declaration, dict) else None
        if type(value) is not type(expected) or value != expected:
            raise ValueError("Unsupported current wire " + name + " declaration")
        locked_name = "messageSchemaVersion" if name == "schemaVersion" else name
        if type(row.get(locked_name)) is not type(expected) or row[locked_name] != expected:
            raise ValueError("Unsupported locked wire " + locked_name + " declaration")
        observed[locked_name] = value
    declaration = properties.get("modelSchemaVersion")
    model_versions = declaration.get("enum", [declaration.get("const")]) if isinstance(declaration, dict) else []
    if not isinstance(model_versions, list) or not all(type(v) is int and v > 0 for v in model_versions) or observed["modelSchemaVersion"] not in model_versions:
        raise ValueError("Framework model does not match PrepareConfig model schema")
    if type(row.get("modelSchemaVersion")) is not int or row["modelSchemaVersion"] <= 0:
        raise ValueError("Invalid locked model schema declaration")
    dependencies = _CHECKER.load(root / "web/package.json").get("dependencies")
    if not isinstance(dependencies, dict):
        raise ValueError("Missing Forward Web dependencies")
    packages = {}
    for directory, field in _SHARED.items():
        package = _CHECKER.load(root / "web/shared" / directory / "package.json")
        name = "@powercomm/" + directory
        if package.get("name") != name:
            raise ValueError("Shared package identity does not match its directory")
        observed[field] = _version(package.get("version"), name)
        _version(row.get(field), "locked " + field)
        _version(selection.get(field), "locked selection " + field)
        dependency = dependencies.get(name)
        if (not isinstance(dependency, str) or not dependency.startswith("file:")
                or (root / "web" / dependency[5:]).resolve() != (root / "web/shared" / directory).resolve()):
            raise ValueError("Shared package must use its selected local dependency")
        packages[directory] = package
    peers = packages["point-ui"].get("peerDependencies")
    if not isinstance(peers, dict) or peers.get("@powercomm/binding-ui") != observed["sharedBindingUiVersion"]:
        raise ValueError("Point UI binding peer does not match the actual binding package")
    for field in _DIGESTS:
        if not isinstance(selection.get(field), str) or not re.fullmatch(r"[0-9a-f]{64}", selection[field]):
            raise ValueError("Invalid locked input digest")
    digests = _CHECKER.digests(root)
    return observed, digests, selection, row


def compatibility_evidence(root: Path, framework: Path, allow_development: bool = False) -> dict:
    """Require strict compatibility unless an explicit development opt-in is supplied.

    A fallback records mismatched reviewed inputs; it never grants formal release
    compatibility. Structural/wire/dependency failures are not bypassable.
    """
    root, framework = Path(root).resolve(), Path(framework).resolve()
    try:
        result = _CHECKER.verify(root, framework)
    except ValueError as error:
        if not allow_development:
            raise
        observed, digests, selection, row = _development_observations(root, framework)
        label, separator, _ = str(error).partition(" mismatch:")
        if not separator or label not in _COMPARISONS:
            raise
        return {
            "status": "development-evidence", "releaseCompatibilityVerified": False,
            "lockedMatrixId": selection["matrixId"], "strictFailure": label + " mismatch",
            "observed": observed, "currentInputDigests": digests,
            "upgradePolicy": row["upgradePolicy"],
            "requiresExplicitAuthorityMigration": row["requiresExplicitAuthorityMigration"],
        }
    return {**result, "status": "verified", "releaseCompatibilityVerified": True,
            "lockedMatrixId": result["matrixId"]}
