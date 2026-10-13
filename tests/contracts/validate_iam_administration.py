#!/usr/bin/env python3
"""Validate the administration boundary and reject ambiguous/unsafe payloads."""
import json
from pathlib import Path
from jsonschema import Draft202012Validator, FormatChecker

root = Path(__file__).resolve().parents[2]
base = root / "contracts/http/v1"
validators = {kind: Draft202012Validator(json.loads((base / f"iam-administration-{kind}.schema.json").read_text()), format_checker=FormatChecker()) for kind in ("query", "request", "response")}
for validator in validators.values():
    Draft202012Validator.check_schema(validator.schema)

def accept(kind, value):
    validators[kind].validate(value)

def reject(kind, value):
    assert not validators[kind].is_valid(value), (kind, value)

user = {"schemaVersion": 1, "projectId": "project-1", "operation": "createUser", "user": {"userId": "new-user", "username": "operator", "displayName": "操作员", "enabled": True}, "password": "test-password-123"}
accept("request", user)
reject("request", {**user, "approved": True})
reject("request", {**user, "expectedRowVersion": "1"})
reject("request", {**user, "role": {"name": "admin", "enabled": True, "permissions": []}})
reject("request", {**user, "password": "short"})
update = {"schemaVersion": 1, "projectId": "project-1", "operation": "updateUser", "expectedRowVersion": "9007199254740993", "user": {"userId": "new-user", "displayName": "操作员", "enabled": False}}
accept("request", update)
reject("request", {**update, "expectedRowVersion": 9007199254740993})
reject("request", {**update, "password": "unsolicited-reset"})
reject("request", {**update, "user": {"displayName": "操作员", "enabled": True}})
accept("query", {"schemaVersion": "1", "projectId": "project-1", "section": "audit", "export": "true", "fromUtc": "2026-10-12T00:00:00Z"})
reject("query", {"schemaVersion": "1", "projectId": "project-1", "section": "users", "export": "true"})
query = {"schemaVersion": "1", "projectId": "project-1"}
for section in ("sessions", "access"):
    accept("query", {**query, "section": section, "userId": "new-user"})
    reject("query", {**query, "section": section})
accept("query", {**query, "section": "capabilities"})
reject("query", {**query, "section": "capabilities", "userId": "new-user"})
reject("query", {**query, "section": "audit", "userId": "new-user"})
accept("query", {**query, "section": "memberCandidate", "username": "operator"})
reject("query", {**query, "section": "memberCandidate", "username": "operator", "limit": 10})
reject("query", {**query, "section": "memberCandidate"})
for field, value in {"moduleId": "equipment", "requestId": "request-1", "taskId": "task-1",
                     "commandId": "command-1", "reasonCode": "USER_REQUEST", "relatedUserId": "new-user"}.items():
    accept("query", {**query, "section": "audit", field: value})
    reject("query", {**query, "section": "users", field: value})
maintenance = {"schemaVersion": 1, "projectId": "project-1", "targetUserId": "new-user", "expectedRowVersion": "2"}
for operation in ("addProjectMember", "removeProjectMember"):
    accept("request", {**maintenance, "operation": operation})
    reject("request", {**maintenance, "operation": operation, "password": "test-password-123"})
reset = {**maintenance, "operation": "resetPassword", "password": "test-password-123"}
accept("request", reset)
reject("request", {key: value for key, value in reset.items() if key != "expectedRowVersion"})
reject("request", {**reset, "auditContext": {"actorId": "admin"}})
session = {**maintenance, "operation": "revokeSession", "sessionId": "session-1"}
accept("request", session)
reject("request", {key: value for key, value in session.items() if key != "sessionId"})
response = {"schemaVersion": 1, "projectId": "project-1", "users": [], "roles": [], "bindings": [], "systems": [], "audit": [], "permissions": [], "nextAfter": ""}
accept("response", response)
account = {"userId": "new-user", "username": "operator", "displayName": "操作员", "enabled": True, "passwordChangeRequired": True, "authzVersion": "1", "rowVersion": "9007199254740993", "createdAt": "2026-10-13T00:00:00Z", "updatedAt": "2026-10-13T00:00:00Z"}
accept("response", {**response, "users": [account]})
reject("response", {**response, "users": [{**account, "derivedKey": "private"}]})
auth = Draft202012Validator(json.loads((base / "auth-session.schema.json").read_text()), format_checker=FormatChecker())
Draft202012Validator.check_schema(auth.schema)
restricted = {"schemaVersion": "1", "user": {"userId": "new-user", "username": "operator", "displayName": "操作员", "passwordChangeRequired": True}, "authzVersion": "1", "session": {"idleExpiresAt": "2026-10-13T00:30:00Z", "absoluteExpiresAt": "2026-10-13T08:00:00Z"}, "availableWorkspaces": [], "csrfToken": "A" * 43}
auth.validate(restricted)
assert not auth.is_valid({**restricted, "user": {**restricted["user"], "passwordChangeRequired": "true"}})
print("IAM administration schemas: valid payloads and privilege/credential/version rejection passed")
