-- kingbase migration input; real database verification remains required.
INSERT INTO iam_role_delegable_permissions (role_id, permission_key, created_at)
SELECT p.role_id, p.permission_key, p.created_at FROM iam_role_permissions p
WHERE EXISTS (SELECT 1 FROM iam_role_permissions manager
              WHERE manager.role_id = p.role_id AND manager.permission_key = 'iam.role.manage')
  AND NOT EXISTS (SELECT 1 FROM iam_role_delegable_permissions d
                  WHERE d.role_id = p.role_id AND d.permission_key = p.permission_key)
