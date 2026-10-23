CREATE TABLE IF NOT EXISTS project_scope_graphs (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    graph_version BIGINT UNSIGNED NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    content_sha256 VARCHAR(64) NOT NULL,
    graph_json MEDIUMBLOB NOT NULL,
    created_at DATETIME(6) NOT NULL,
    PRIMARY KEY(project_id,graph_version),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
    CHECK(graph_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
