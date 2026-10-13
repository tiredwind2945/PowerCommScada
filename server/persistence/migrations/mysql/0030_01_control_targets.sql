CREATE TABLE IF NOT EXISTS project_control_targets (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    targets_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY (revision_id),
    CONSTRAINT fk_ctrl_targets_rev FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_ctrl_targets_ver CHECK (row_version > 0),
    CONSTRAINT chk_ctrl_targets_size CHECK (OCTET_LENGTH(targets_json) BETWEEN 1 AND 131072)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
