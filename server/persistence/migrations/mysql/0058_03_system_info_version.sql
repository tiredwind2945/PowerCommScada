UPDATE iam_users SET authz_version = authz_version + 1, row_version = row_version + 1,
  updated_at = UTC_TIMESTAMP(6)
WHERE user_id IN (SELECT subject_id FROM iam_subject_role_scope_bindings
                 WHERE role_id = 'builtin-administrator' AND subject_type = 'human_user')
  AND EXISTS (SELECT 1 FROM iam_role_permissions
              WHERE role_id = 'builtin-administrator' AND permission_key = 'system.info.read')
