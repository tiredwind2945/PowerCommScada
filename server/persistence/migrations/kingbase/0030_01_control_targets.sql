-- KingbaseES migration input; real target database verification remains required.
CREATE TABLE project_control_targets (
    revision_id VARCHAR(64) NOT NULL PRIMARY KEY,
    row_version BIGINT NOT NULL,
    targets_json BYTEA NOT NULL,
    CONSTRAINT fk_ctrl_targets_rev FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_ctrl_targets_ver CHECK (row_version > 0),
    CONSTRAINT chk_ctrl_targets_size CHECK (OCTET_LENGTH(targets_json) BETWEEN 1 AND 131072)
)
