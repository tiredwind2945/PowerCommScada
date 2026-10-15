CREATE TABLE IF NOT EXISTS project_engineering_setups (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    setup_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY (revision_id),
    CONSTRAINT fk_engineering_setup_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_engineering_setup_version CHECK (row_version > 0),
    CONSTRAINT chk_engineering_setup_size CHECK (OCTET_LENGTH(setup_json) BETWEEN 1 AND 16777215)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
