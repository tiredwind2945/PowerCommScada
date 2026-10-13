CREATE TABLE IF NOT EXISTS project_equipment_operations (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    request_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    content_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    saved_directory_row_version BIGINT UNSIGNED NOT NULL,
    saved_revision_row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    PRIMARY KEY (project_id, operation_id),
    KEY ix_equipment_operation_revision (revision_id, created_at),
    CONSTRAINT fk_equipment_operation_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_equipment_operation_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_equipment_operation_versions CHECK (saved_directory_row_version > 0 AND saved_revision_row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
