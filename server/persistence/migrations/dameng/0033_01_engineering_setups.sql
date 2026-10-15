-- DM input; real database verification remains required.
CREATE TABLE project_engineering_setups (
    revision_id VARCHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    setup_json BLOB NOT NULL,
    PRIMARY KEY (revision_id),
    CONSTRAINT fk_engineering_setup_revision FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_engineering_setup_version CHECK (row_version > 0)
)
