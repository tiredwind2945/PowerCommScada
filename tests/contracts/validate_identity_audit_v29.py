#!/usr/bin/env python3
"""Migration/contract checks independent of unavailable vendor database environments."""
import json, pathlib, re
root=pathlib.Path(__file__).resolve().parents[2]
for vendor in ['mysql','kingbase','dameng']:
 base=root/'server'/'persistence'/'migrations'/vendor
 create=(base/'0029_01_identity_delegable_permissions.sql').read_text();backfill=(base/'0029_02_identity_delegable_permissions_backfill.sql').read_text();audit=(base/'0029_03_shared_audit_context.sql').read_text()
 assert 'iam_role_delegable_permissions' in create and 'PRIMARY KEY (role_id, permission_key)' in create
 assert "manager.permission_key = 'iam.role.manage'" in backfill and 'NOT EXISTS' in backfill
 for suffix in range(1,7): assert (base/f'0029_02_{suffix:02d}_legacy_permission_compatibility.sql').exists()
 for column in ['module_id','request_id','session_id','source_id','reason_code','task_id','command_id','config_revision','authz_version','payload_sha256']: assert column in audit
 assert not re.search(r'(?i)\b(DROP|DELETE|TRUNCATE)\b',audit)
for name in ['contracts/audit/v1/audit-event.schema.json','contracts/package/v2/identity-authorization.schema.json','contracts/package/v2/identity-administration-audit.schema.json']:json.loads((root/name).read_text())
print('v29 migration inputs and versioned audit/delegation schema checks passed; vendor execution remains unverified')
