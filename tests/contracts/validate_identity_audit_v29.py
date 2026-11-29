#!/usr/bin/env python3
"""Check MySQL migration inputs and versioned identity and audit contracts."""
import json
from pathlib import Path
import re

root = Path(__file__).resolve().parents[2]
migrations = root / 'server/persistence/migrations/mysql'
create = (migrations / '0029_01_identity_delegable_permissions.sql').read_text(encoding='utf-8')
backfill = (migrations / '0029_02_identity_delegable_permissions_backfill.sql').read_text(encoding='utf-8')
audit = (migrations / '0029_03_shared_audit_context.sql').read_text(encoding='utf-8')

assert 'iam_role_delegable_permissions' in create
assert 'PRIMARY KEY (role_id, permission_key)' in create
assert "manager.permission_key = 'iam.role.manage'" in backfill
assert 'NOT EXISTS' in backfill
for suffix in range(1, 7):
    assert (migrations / f'0029_02_{suffix:02d}_legacy_permission_compatibility.sql').exists()
for column in (
    'module_id', 'request_id', 'session_id', 'source_id', 'reason_code', 'task_id',
    'command_id', 'config_revision', 'authz_version', 'payload_sha256',
):
    assert column in audit
assert not re.search(r'(?i)\b(DROP|DELETE|TRUNCATE)\b', audit)

for path in (
    'contracts/audit/v1/audit-event.schema.json',
    'contracts/package/v2/identity-authorization.schema.json',
    'contracts/package/v2/identity-administration-audit.schema.json',
):
    json.loads((root / path).read_text(encoding='utf-8'))

print('v29 MySQL migration inputs and versioned audit/delegation schema checks passed')
