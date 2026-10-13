-- kingbase migration input; real database verification remains required.
INSERT INTO iam_project_users (project_id, user_id)
SELECT DISTINCT b.project_id, b.subject_id FROM iam_subject_role_scope_bindings b
JOIN iam_users u ON u.user_id = b.subject_id
WHERE b.subject_type = 'human_user'
AND NOT EXISTS (SELECT 1 FROM iam_project_users m WHERE m.project_id = b.project_id AND m.user_id = b.subject_id)
