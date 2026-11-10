-- Future KingbaseES adapter input; verify against a real Kingbase database.
ALTER TABLE project_node_runtime_artifacts DROP CONSTRAINT chk_node_runtime_model_size, ADD CONSTRAINT chk_node_runtime_model_size CHECK (OCTET_LENGTH(model_json) BETWEEN 1 AND 49283072)
