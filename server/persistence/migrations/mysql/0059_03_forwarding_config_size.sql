ALTER TABLE project_forwarding_configs DROP CHECK chk_fwd_config_size, ADD CONSTRAINT chk_fwd_config_size CHECK (OCTET_LENGTH(configuration_json) BETWEEN 1 AND 134217728)
