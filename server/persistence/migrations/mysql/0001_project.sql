CREATE TABLE IF NOT EXISTS projects (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    name VARCHAR(200) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs NOT NULL,
    project_status VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    active_revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (project_id),
    INDEX ix_projects_status (project_status),
    CONSTRAINT chk_projects_status CHECK (
        project_status IN ('pending_activation', 'active', 'disabled')
    ),
    CONSTRAINT chk_projects_active_revision CHECK (
        project_status <> 'active' OR active_revision_id IS NOT NULL
    ),
    CONSTRAINT chk_projects_row_version CHECK (row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
