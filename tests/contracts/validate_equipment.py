#!/usr/bin/env python3
"""Validate captured equipment HTTP/package JSON using the published schemas.

Browser capture: POWERCOMMSCADA_EQUIPMENT_ARTIFACT=/tmp/equipment.json
    python3 tests/contracts/validate_equipment.py /tmp/equipment.json
Single response files can instead be supplied with --draft/--save/--operation/
--published; --save-request validates the actual submitted PUT body.
No generated example payload or mirrored directory validator is used.
"""

import argparse
import json
import sys
from pathlib import Path
from urllib.parse import urldefrag

import jsonschema


ROOT = Path(__file__).resolve().parents[2]
CONTRACTS = ROOT / "contracts"
EQUIPMENT = CONTRACTS / "equipment/v1"
MAXIMUM_FILE_BYTES = 32 * 1024 * 1024


def load_json(path):
    path = Path(path)
    with path.open("rb") as stream:
        payload = stream.read(MAXIMUM_FILE_BYTES + 1)
    if len(payload) > MAXIMUM_FILE_BYTES:
        raise ValueError(f"{path}: captured JSON exceeds the 32 MiB file budget")
    return json.loads(payload)


def references(value):
    if isinstance(value, dict):
        if "$ref" in value:
            yield value["$ref"]
        for child in value.values():
            yield from references(child)
    elif isinstance(value, list):
        for child in value:
            yield from references(child)


class Contracts:
    def __init__(self):
        self.documents = {}
        self.store = {}
        paths = sorted(EQUIPMENT.glob("*.schema.json"))
        paths.extend(CONTRACTS / "package/v1" / f"equipment-{kind}.schema.json"
                     for kind in ("directory", "operation"))
        paths.append(CONTRACTS / "http/v1/error.schema.json")
        for path in paths:
            document = load_json(path)
            jsonschema.Draft202012Validator.check_schema(document)
            self.documents[path.relative_to(CONTRACTS).as_posix()] = (path, document)
            # Register the same published document at its local file URL,
            # declared ID and logical HTTPS location. No schema is rewritten;
            # filenames alone are ambiguous across equipment/ and package/.
            aliases = {path.as_uri(),
                       "https://powercomm.local/contracts/" + path.relative_to(CONTRACTS).as_posix()}
            if "$id" in document:
                aliases.add(document["$id"])
            for alias in aliases:
                if alias in self.store and self.store[alias] != document:
                    raise ValueError(f"Conflicting local schema ID: {alias}")
                self.store[alias] = document
        for name, (path, document) in self.documents.items():
            resolver = self.resolver(path, document)
            for ref in references(document):
                # Resolves actual published relative/fragment refs, including
                # equipment-package -> directory. A missing ref is a failure.
                resolver.resolve(ref)

    def local_only(self, uri):
        resource = urldefrag(uri)[0]
        if resource not in self.store:
            raise ValueError(f"Unregistered schema reference (network disabled): {uri}")
        return self.store[resource]

    def resolver(self, path, document):
        return jsonschema.RefResolver(
            base_uri=path.as_uri(), referrer=document, store=self.store,
            handlers={scheme: self.local_only for scheme in ("http", "https", "file", "urn")})

    def validate(self, kind, value, label):
        selections = {
            "draft": ("equipment/v1/equipment-api.schema.json", "directoryResponse"),
            "published": ("equipment/v1/equipment-api.schema.json", "directoryResponse"),
            "save-request": ("equipment/v1/equipment-api.schema.json", "saveRequest"),
            "save": ("equipment/v1/equipment-api.schema.json", "saveReceipt"),
            "operation": ("equipment/v1/equipment-api.schema.json", "saveReceipt"),
            "directory-record": ("package/v1/equipment-directory.schema.json", None),
            "operation-record": ("package/v1/equipment-operation.schema.json", None),
            "error": ("http/v1/error.schema.json", None),
        }
        name, fragment = selections[kind]
        path, document = self.documents[name]
        schema = {"$ref": path.as_uri() + (f"#/$defs/{fragment}" if fragment else "")}
        validator = jsonschema.Draft202012Validator(
            schema, resolver=self.resolver(path, document), format_checker=jsonschema.FormatChecker())
        errors = sorted(validator.iter_errors(value), key=lambda error: str(list(error.absolute_path)))
        if errors:
            details = []
            for error in errors[:10]:
                location = "$" + "".join(f"[{item}]" if isinstance(item, int) else f".{item}"
                                         for item in error.absolute_path)
                details.append(f"{location}: {error.message}")
            raise ValueError(f"{label} violates {name}" + (f"#/$defs/{fragment}" if fragment else "")
                             + ":\n  " + "\n  ".join(details))
        print(f"PASS {label}: published {kind} schema")


def require_equal(left, right, message):
    if left != right:
        raise ValueError(message)


def validate_capture(contracts, path, phase):
    capture = load_json(path)
    if not isinstance(capture, dict):
        raise ValueError(f"{path}: browser capture must be an object keyed by workflow step")
    steps = {
        "draftBefore": "draft", "saveRequest": "save-request", "saveReceipt": "save",
        "operationReceipt": "operation", "draftAfter": "draft", "publishedAfter": "published",
    }
    required = set(steps) | {"publishedBefore"}
    if phase == "draft":
        required.remove("publishedAfter")
    missing = required - set(capture)
    unknown = set(capture) - (set(steps) | {"publishedBefore"})
    if missing or unknown:
        raise ValueError(f"{path}: capture keys missing={sorted(missing)} unknown={sorted(unknown)}")
    for step, kind in steps.items():
        if step in capture:
            contracts.validate(kind, capture[step], f"{path}:{step}")
    before = capture["publishedBefore"]
    if not isinstance(before, dict) or set(before) != {"status", "body"} or before["status"] != 404:
        raise ValueError(f"{path}: publishedBefore must capture the actual status=404 and body")
    contracts.validate("error", before["body"], f"{path}:publishedBefore.body")
    require_equal(before["body"]["code"], "EQUIPMENT_NOT_PUBLISHED",
                  f"{path}: pre-publication 404 is not the not-published response")

    # These compare captured messages from one workflow; they do not mirror
    # server validation. They detect wrong project/revision/operation evidence
    # and show that saving leaves the actual directory content intact.
    submitted = capture["saveRequest"]
    receipt = capture["saveReceipt"]
    operation = capture["operationReceipt"]
    for step in steps:
        if step in capture:
            require_equal(capture[step]["projectId"], submitted["projectId"],
                          f"{path}:{step} belongs to a different project")
            require_equal(capture[step]["revisionId"], submitted["revisionId"],
                          f"{path}:{step} belongs to a different revision")
    for key in ("projectId", "revisionId", "operationId", "directoryRowVersion", "revisionRowVersion", "contentSha256"):
        require_equal(operation[key], receipt[key], f"{path}: operation receipt changed {key}")
    require_equal(receipt["operationId"], submitted["operationId"], f"{path}: returned a different operation ID")
    require_equal(capture["draftAfter"]["rowVersion"], receipt["directoryRowVersion"],
                  f"{path}: saved directory version does not match the captured receipt")
    require_equal(capture["draftAfter"]["revisionRowVersion"], receipt["revisionRowVersion"],
                  f"{path}: saved revision version does not match the captured receipt")
    require_equal(capture["draftAfter"]["directory"], submitted["directory"],
                  f"{path}: saved directory differs from the actual submitted payload")
    if "publishedAfter" in capture:
        require_equal(capture["publishedAfter"]["directory"], capture["draftAfter"]["directory"],
                      f"{path}: published directory differs from the saved draft")
    print(f"PASS {path}: captured workflow identities, receipt and directory content")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", nargs="*", help="Browser capture JSON from POWERCOMMSCADA_EQUIPMENT_ARTIFACT")
    parser.add_argument("--phase", choices=("draft", "complete"), default="complete",
                        help="draft permits an unfinished capture without publishedAfter")
    parser.add_argument("--check-schemas", action="store_true", help="Check published schemas and all local refs without response files")
    for kind in ("draft", "save-request", "save", "operation", "published", "directory-record", "operation-record"):
        parser.add_argument("--" + kind, action="append", default=[], metavar="JSON", help=f"Validate one raw {kind} JSON file")
    args = parser.parse_args()
    inputs = [(kind, path) for kind in ("draft", "save-request", "save", "operation", "published", "directory-record", "operation-record")
              for path in getattr(args, kind.replace("-", "_"))]
    if not args.capture and not inputs and not args.check_schemas:
        parser.error("Supply a captured JSON file, individual response files, or --check-schemas")
    try:
        contracts = Contracts()
        print("PASS published equipment schemas and local relative/fragment references")
        for path in args.capture:
            validate_capture(contracts, path, args.phase)
        for kind, path in inputs:
            contracts.validate(kind, load_json(path), path)
    except (OSError, ValueError, jsonschema.exceptions.SchemaError, jsonschema.exceptions.RefResolutionError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
