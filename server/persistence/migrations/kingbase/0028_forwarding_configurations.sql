-- KingbaseES migration input; real database verification remains required.
CREATE TABLE project_forwarding_configs (
    revision_id VARCHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    configuration_json BYTEA NOT NULL,
    PRIMARY KEY (revision_id),
    CONSTRAINT fk_fwd_config_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_fwd_config_version CHECK (row_version > 0),
    CONSTRAINT chk_fwd_config_size CHECK (OCTET_LENGTH(configuration_json) BETWEEN 1 AND 2097152)
)
