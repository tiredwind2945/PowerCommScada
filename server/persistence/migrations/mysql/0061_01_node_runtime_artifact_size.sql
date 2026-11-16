ALTER TABLE project_node_runtime_artifacts DROP CHECK chk_node_runtime_model_size, ADD CONSTRAINT chk_node_runtime_model_size CHECK (OCTET_LENGTH(model_json) BETWEEN 1 AND 268435456)
