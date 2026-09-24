CREATE TABLE IF NOT EXISTS project_node_runtime_artifacts (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    source_row_version BIGINT UNSIGNED NOT NULL,
    model_json MEDIUMBLOB NOT NULL,
    model_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (revision_id, node_id),
    CONSTRAINT fk_node_runtime_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_node_runtime_versions CHECK (
        source_row_version > 0 AND row_version > 0),
    CONSTRAINT chk_node_runtime_model_size CHECK (
        OCTET_LENGTH(model_json) BETWEEN 1 AND 8388608)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
