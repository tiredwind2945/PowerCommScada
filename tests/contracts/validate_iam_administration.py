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

# Explicit inherited-read policy never passes a legacy package declaration.
import copy
stamp = "2026-10-23T00:00:00.000Z"
binding = dict(bindingId="binding-1", subjectType="human_user", subjectId="user-1", roleId="role-1", projectId="project-1", scopeType="area", scopeId="area-1", validFrom="", validUntil="", enabled=True, rowVersion="1", createdAt=stamp, updatedAt=stamp, scopeMatchPolicy="descendant_read_v1")
role = dict(roleId="role-1", name="Viewer", permissions=["point.read"], delegablePermissions=[], enabled=True, rowVersion="1", createdAt=stamp, updatedAt=stamp)
package = dict(recordType="identityAuthorization", schemaVersion=3, roles=[role], bindings=[binding])
new_package = Draft202012Validator(json.loads((root / "contracts/package/v3/identity-authorization.schema.json").read_text()), format_checker=FormatChecker())
old_package = Draft202012Validator(json.loads((root / "contracts/package/v2/identity-authorization.schema.json").read_text()), format_checker=FormatChecker())
Draft202012Validator.check_schema(new_package.schema)
new_package.validate(package)
assert not old_package.is_valid(package)
missing = copy.deepcopy(package); missing["bindings"][0].pop("scopeMatchPolicy"); assert not new_package.is_valid(missing)
missing["schemaVersion"] = 2; old_package.validate(missing)
invalid = copy.deepcopy(package); invalid["bindings"][0]["scopeMatchPolicy"] = "descendant_write_v1"; assert not new_package.is_valid(invalid)
invalid = copy.deepcopy(package); invalid["bindings"][0]["scopeType"] = "point"; assert not new_package.is_valid(invalid)
request_binding = {key: value for key, value in binding.items() if key not in ("projectId", "rowVersion", "createdAt", "updatedAt")}
request = dict(schemaVersion=1, projectId="project-1", operation="createBinding", binding=request_binding)
accept("request", request)
request["binding"]["scopeMatchPolicy"] = True; reject("request", request)
print("Inherited-read policy and authorization package v3 compatibility validated")

for category in ('operation','event','security','performance','network','system'):
    for level in ('info','warning','error'):
        accept('query',dict(schemaVersion='1',projectId='project-1',section='audit',category=category,level=level))
for key,value in [('category',''),('category','unknown'),('level','debug'),('level','')]:
    reject('query',dict(schemaVersion='1',projectId='project-1',section='audit',**{key:value}))
reject('query',dict(schemaVersion='1',projectId='project-1',section='users',category='performance'))
print('Six log categories and three levels validated')
record=dict(auditId='1',projectId='',actorId='scada-runtime',action='performance.http.window',subjectType='audit',subjectId='http',outcome='success',occurredAt='2026-11-14T01:00:00Z',details={},categories=['performance'],level='info')
accept('response',{**response,'audit':[record]})
reject('response',{**response,'audit':[{**record,'categories':['performance','performance']}]})
reject('response',{**response,'audit':[{**record,'categories':['unknown']}]})
reject('response',{**response,'audit':[{**record,'level':'debug'}]})
