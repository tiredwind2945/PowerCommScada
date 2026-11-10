-- Future KingbaseES adapter input; verify the generated old constraint name against a real database.
ALTER TABLE project_publication_batch_nodes DROP CONSTRAINT project_publication_batch_nodes_check, ADD CONSTRAINT chk_batch_legacy_input_count CHECK ((input_count IS NULL OR input_count BETWEEN 0 AND 100000) AND derived IN (0,1) AND row_version>0)
