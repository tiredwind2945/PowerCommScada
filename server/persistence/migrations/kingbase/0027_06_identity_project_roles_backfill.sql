-- kingbase migration input; real database verification remains required.
INSERT INTO iam_project_roles (project_id, role_id)
SELECT DISTINCT b.project_id, b.role_id FROM iam_subject_role_scope_bindings b
WHERE NOT EXISTS (SELECT 1 FROM iam_project_roles m WHERE m.project_id = b.project_id AND m.role_id = b.role_id)
