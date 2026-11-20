ALTER TABLE project_control_operations DROP CONSTRAINT chk_ctrl_ops_size, ADD CONSTRAINT chk_ctrl_ops_size CHECK (OCTET_LENGTH(result_json) BETWEEN 1 AND 67108864)
