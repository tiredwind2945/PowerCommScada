CREATE TABLE IF NOT EXISTS project_scope_security_heads (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    graph_version BIGINT UNSIGNED NOT NULL DEFAULT 0,
    iam_version BIGINT UNSIGNED NOT NULL DEFAULT 1,
    content_sha256 VARCHAR(64) NULL,
    pending_publication_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    PRIMARY KEY(project_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    CHECK(iam_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
