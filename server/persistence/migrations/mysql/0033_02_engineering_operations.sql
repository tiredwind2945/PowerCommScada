CREATE TABLE IF NOT EXISTS project_engineering_operations (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    action VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    request_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    setup_row_version BIGINT UNSIGNED NOT NULL,
    revision_row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    PRIMARY KEY (project_id, operation_id),
    KEY ix_engineering_operation_revision (revision_id),
    CONSTRAINT fk_engineering_operation_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_engineering_operation_revision FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_engineering_operation_action CHECK (action IN ('initialize','save','generate')),
    CONSTRAINT chk_engineering_operation_versions CHECK (setup_row_version > 0 AND revision_row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
