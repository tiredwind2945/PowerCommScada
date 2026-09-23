CREATE TABLE IF NOT EXISTS project_revisions (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    based_on_revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    revision_number BIGINT UNSIGNED NOT NULL,
    revision_status VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    change_note VARCHAR(500) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (revision_id),
    UNIQUE KEY uq_project_revisions_number (project_id, revision_number),
    INDEX ix_project_revisions_status (project_id, revision_status),
    CONSTRAINT fk_project_revisions_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_project_revisions_base FOREIGN KEY (based_on_revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_project_revisions_status CHECK (revision_status IN ('draft', 'published')),
    CONSTRAINT chk_project_revisions_versions CHECK (revision_number > 0 AND row_version > 0),
    CONSTRAINT chk_project_revisions_base CHECK (
        based_on_revision_id IS NULL OR based_on_revision_id <> revision_id
    )
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
