-- KingbaseES input; real database verification remains required.
CREATE TABLE project_engineering_setups (
    revision_id VARCHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    setup_json BYTEA NOT NULL,
    PRIMARY KEY (revision_id),
    CONSTRAINT fk_engineering_setup_revision FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_engineering_setup_version CHECK (row_version > 0),
    CONSTRAINT chk_engineering_setup_size CHECK (OCTET_LENGTH(setup_json) BETWEEN 1 AND 16777215)
)
