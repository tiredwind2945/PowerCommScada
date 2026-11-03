CREATE TABLE IF NOT EXISTS forward_node_project_grants (
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    enabled TINYINT(1) NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (node_id, project_id),
    CONSTRAINT fk_forward_grant_node FOREIGN KEY (node_id) REFERENCES forward_node_credentials(node_id),
    CONSTRAINT fk_forward_grant_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT chk_forward_grant_enabled CHECK (enabled IN (0,1)),
    CONSTRAINT chk_forward_grant_version CHECK (row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
