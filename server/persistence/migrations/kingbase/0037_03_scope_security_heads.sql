CREATE TABLE IF NOT EXISTS project_scope_security_heads (
    project_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NULL,
    graph_version NUMERIC(20,0) NOT NULL DEFAULT 0,
    iam_version NUMERIC(20,0) NOT NULL DEFAULT 1,
    content_sha256 VARCHAR(64) NULL,
    pending_publication_id VARCHAR(64) NULL,
    PRIMARY KEY(project_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    CHECK(iam_version > 0)
)
