ALTER TABLE iam_subject_role_scope_bindings ADD CONSTRAINT chk_iam_scope_match_policy CHECK (scope_match_policy IN ('exact_v1','descendant_read_v1'))
