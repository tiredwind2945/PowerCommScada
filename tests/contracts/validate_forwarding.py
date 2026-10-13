#!/usr/bin/env python3
"""Validate actual forwarding HTTP/package evidence against published contracts.

Capture the real browser/API workflow with POWERCOMMSCADA_FORWARDING_ARTIFACT,
then run:
    python3 tests/contracts/validate_forwarding.py /tmp/forwarding.json
--phase draft permits a capture collected before publication. Individual raw
responses and codec record fixtures can be supplied through the named flags.
This script uses the formal JSON Schemas, never a generated implementation
mirror or substituted example response. Schema reference resolution is offline.
"""

import argparse
import json
import sys
from pathlib import Path
from urllib.parse import urldefrag

import jsonschema


ROOT = Path(__file__).resolve().parents[2]
CONTRACTS = ROOT / "contracts"
FORWARDING = CONTRACTS / "project/forwarding/v1"
MAXIMUM_FILE_BYTES = 32 * 1024 * 1024


def load_json(path):
    path = Path(path)
    with path.open("rb") as stream:
        payload = stream.read(MAXIMUM_FILE_BYTES + 1)
    if len(payload) > MAXIMUM_FILE_BYTES:
        raise ValueError(f"{path}: evidence exceeds the 32 MiB file budget")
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
        paths = sorted(FORWARDING.glob("*.schema.json"))
        paths.append(CONTRACTS / "http/v1/error.schema.json")
        for path in paths:
            document = load_json(path)
            jsonschema.Draft202012Validator.check_schema(document)
            self.documents[path.relative_to(CONTRACTS).as_posix()] = (path, document)
            aliases = {path.as_uri(), "https://powercomm.local/contracts/"
                       + path.relative_to(CONTRACTS).as_posix()}
            if "$id" in document:
                aliases.add(document["$id"])
            for alias in aliases:
                if alias in self.store and self.store[alias] != document:
                    raise ValueError(f"Conflicting schema ID: {alias}")
                self.store[alias] = document
        for path, document in self.documents.values():
            resolver = self.resolver(path, document)
            for reference in references(document):
                resolver.resolve(reference)

    def local_only(self, uri):
        resource = urldefrag(uri)[0]
        if resource not in self.store:
            raise ValueError(f"Unregistered schema reference; network disabled: {uri}")
        return self.store[resource]

    def resolver(self, path, document):
        return jsonschema.RefResolver(
            base_uri=path.as_uri(), referrer=document, store=self.store,
            handlers={scheme: self.local_only for scheme in ("https", "http", "file", "urn")})

    def validate(self, kind, value, label):
        api = "project/forwarding/v1/forwarding-api.schema.json"
        package = "project/forwarding/v1/forwarding-package.schema.json"
        selections = {
            "draft": (api, "readResponse"), "published": (api, "readResponse"),
            "save-request": (api, "saveRequest"), "save": (api, "saveReceipt"),
            "operation": (api, "saveReceipt"), "sources": (api, "sourceResponse"),
            "configuration-record": (package, "configurationRecord"),
            "operation-record": (package, "operationRecord"),
            "error": ("http/v1/error.schema.json", None),
        }
        name, fragment = selections[kind]
        path, document = self.documents[name]
        schema = {"$ref": path.as_uri() + (f"#/$defs/{fragment}" if fragment else "")}
        validator = jsonschema.Draft202012Validator(
            schema, resolver=self.resolver(path, document),
            format_checker=jsonschema.FormatChecker())
        errors = sorted(validator.iter_errors(value), key=lambda error: str(list(error.absolute_path)))
        if errors:
            details = []
            for error in errors[:10]:
                location = "$" + "".join(f"[{item}]" if isinstance(item, int) else f".{item}"
                                         for item in error.absolute_path)
                details.append(f"{location}: {error.message}")
            raise ValueError(f"{label} violates {name}"
                             + (f"#/$defs/{fragment}" if fragment else "")
                             + ":\n  " + "\n  ".join(details))
        print(f"PASS {label}: published {kind} schema")


def require_equal(left, right, message):
    if left != right:
        raise ValueError(message)


def validate_capture(contracts, path, phase):
    capture = load_json(path)
    if not isinstance(capture, dict):
        raise ValueError(f"{path}: capture must contain named workflow steps")
    steps = {"draftBefore": "draft", "saveRequest": "save-request", "saveReceipt": "save",
             "operationReceipt": "operation", "draftAfter": "draft",
             "publishedAfter": "published", "sourcesAfter": "sources"}
    required = set(steps) - {"sourcesAfter"} | {"publishedBefore"}
    if phase == "draft":
        required.remove("publishedAfter")
    missing = required - set(capture)
    unknown = set(capture) - (set(steps) | {"publishedBefore"})
    if missing or unknown:
        raise ValueError(f"{path}: capture keys missing={sorted(missing)} unknown={sorted(unknown)}")
    for step, kind in steps.items():
        if step in capture:
            contracts.validate(kind, capture[step], f"{path}:{step}")
    published_before = capture["publishedBefore"]
    if not isinstance(published_before, dict) or set(published_before) != {"status", "body"}:
        raise ValueError(f"{path}: publishedBefore must retain actual HTTP status and JSON body")
    status = published_before["status"]
    if type(status) is not int or status not in (200, 404):
        raise ValueError(f"{path}: publishedBefore must capture HTTP 200 or not-published HTTP 404")
    if status == 404:
        contracts.validate("error", published_before["body"], f"{path}:publishedBefore.body")
        require_equal(published_before["body"]["code"], "FORWARDING_NOT_PUBLISHED",
                      f"{path}: the pre-publication error is not not-published")
    else:
        contracts.validate("published", published_before["body"], f"{path}:publishedBefore.body")

    # Compare real messages from a single workflow. These checks establish
    # evidence identity/content consistency without reproducing server rules.
    submitted = capture["saveRequest"]
    receipt = capture["saveReceipt"]
    operation = capture["operationReceipt"]
    before = capture["draftBefore"]
    after = capture["draftAfter"]
    for step in steps:
        if step not in capture:
            continue
        for key in ("projectId", "revisionId"):
            require_equal(capture[step][key], submitted[key],
                          f"{path}:{step} has a different {key}")
    require_equal(before["configurationRowVersion"], submitted["expectedConfigurationRowVersion"],
                  f"{path}: save input does not use the captured configuration CAS")
    require_equal(before["revisionRowVersion"], submitted["expectedRevisionRowVersion"],
                  f"{path}: save input does not use the captured revision CAS")
    for key in ("projectId", "revisionId", "operationId", "configurationRowVersion",
                "revisionRowVersion", "contentSha256"):
        require_equal(operation[key], receipt[key], f"{path}: operation receipt changed {key}")
    require_equal(receipt["operationId"], submitted["operationId"],
                  f"{path}: saved receipt identifies a different operation")
    require_equal(after["configurationRowVersion"], receipt["configurationRowVersion"],
                  f"{path}: read-back configuration version does not match the receipt")
    require_equal(after["revisionRowVersion"], receipt["revisionRowVersion"],
                  f"{path}: read-back revision version does not match the receipt")
    require_equal(after["configuration"], submitted["configuration"],
                  f"{path}: read-back configuration differs from the actual submitted payload")
    require_equal(after["contentSha256"], receipt["contentSha256"],
                  f"{path}: read-back content digest differs from the saved receipt")
    if status == 200:
        require_equal(published_before["body"]["projectId"], submitted["projectId"],
                      f"{path}: pre-publication response has a different project")
        if published_before["body"]["revisionId"] == submitted["revisionId"]:
            raise ValueError(f"{path}: saving a draft unexpectedly selected it as the published revision")
    if "publishedAfter" in capture:
        published = capture["publishedAfter"]
        for key in ("configuration", "configurationRowVersion", "contentSha256"):
            require_equal(published[key], after[key],
                          f"{path}: publication changed the saved {key}")
    if "sourcesAfter" in capture:
        require_equal(capture["sourcesAfter"]["revisionRowVersion"], after["revisionRowVersion"],
                      f"{path}: source page was read from a different draft state")
    print(f"PASS {path}: captured identities, dual CAS, receipts and configuration content")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("capture", nargs="*", help="Actual POWERCOMMSCADA_FORWARDING_ARTIFACT JSON")
    parser.add_argument("--phase", choices=("draft", "complete"), default="complete")
    parser.add_argument("--check-schemas", action="store_true")
    kinds = ("draft", "save-request", "save", "operation", "published", "sources",
             "configuration-record", "operation-record", "error")
    for kind in kinds:
        parser.add_argument("--" + kind, action="append", default=[], metavar="JSON")
    args = parser.parse_args()
    inputs = [(kind, path) for kind in kinds for path in getattr(args, kind.replace("-", "_"))]
    if not args.capture and not inputs and not args.check_schemas:
        parser.error("Supply actual captured JSON, raw response/codec fixtures, or --check-schemas")
    try:
        contracts = Contracts()
        print("PASS published forwarding schemas and offline relative/fragment references")
        for path in args.capture:
            validate_capture(contracts, path, args.phase)
        for kind, path in inputs:
            contracts.validate(kind, load_json(path), path)
    except (OSError, ValueError, KeyError, jsonschema.exceptions.SchemaError,
            jsonschema.exceptions.RefResolutionError) as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
