CREATE TABLE IF NOT EXISTS iam_system_subjects (
    system_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    display_name VARCHAR(256) NOT NULL,
    enabled TINYINT(1) NOT NULL,
    authz_version BIGINT UNSIGNED NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    channel_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    peer_identity VARCHAR(512) NOT NULL,
    trust_mode VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (system_id),
    KEY ix_iam_system_project (project_id, system_id),
    CONSTRAINT fk_iam_system_project FOREIGN KEY (project_id) REFERENCES projects(project_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_iam_system_enabled CHECK (enabled IN (0, 1)),
    CONSTRAINT chk_iam_system_versions CHECK (authz_version > 0 AND row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
