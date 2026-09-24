CREATE TABLE IF NOT EXISTS project_publication_tasks (
    publication_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    initiated_by VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    expected_actual_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL DEFAULT '',
    source_row_version BIGINT UNSIGNED NOT NULL,
    artifact_row_version BIGINT UNSIGNED NOT NULL,
    model_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    activation_required TINYINT UNSIGNED NOT NULL,
    task_status VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (publication_id),
    KEY idx_publication_project_status (project_id, task_status),
    CONSTRAINT fk_publication_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_publication_artifact FOREIGN KEY (revision_id, node_id)
        REFERENCES project_node_runtime_artifacts(revision_id, node_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_publication_versions CHECK (
        source_row_version > 0 AND artifact_row_version > 0 AND row_version > 0),
    CONSTRAINT chk_publication_activation CHECK (activation_required IN (0, 1)),
    CONSTRAINT chk_publication_status CHECK (task_status IN ('pending_authorization', 'expired'))
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
