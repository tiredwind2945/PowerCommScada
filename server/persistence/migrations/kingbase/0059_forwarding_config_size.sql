-- KingbaseES migration input; target database verification remains required.
ALTER TABLE project_forwarding_configs DROP CONSTRAINT chk_fwd_config_size;

ALTER TABLE project_forwarding_configs ADD CONSTRAINT chk_fwd_config_size
    CHECK (OCTET_LENGTH(configuration_json) BETWEEN 1 AND 134217728)
