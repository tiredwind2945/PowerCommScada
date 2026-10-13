-- kingbase migration input; real database verification remains required.
INSERT INTO iam_role_permissions (role_id, permission_key, created_at)
SELECT p.role_id, 'iam.user.reset_password', p.created_at FROM iam_role_permissions p
WHERE p.permission_key = 'iam.user.manage'
  AND NOT EXISTS (SELECT 1 FROM iam_role_permissions present
                  WHERE present.role_id = p.role_id AND present.permission_key = 'iam.user.reset_password')
