INSERT INTO iam_role_delegable_permissions (role_id, permission_key, created_at)
SELECT p.role_id, 'system.info.read', p.created_at FROM iam_role_permissions p
WHERE p.role_id = 'builtin-administrator' AND p.permission_key = 'deployment.manage'
  AND NOT EXISTS (SELECT 1 FROM iam_role_delegable_permissions present
                  WHERE present.role_id = p.role_id AND present.permission_key = 'system.info.read')
