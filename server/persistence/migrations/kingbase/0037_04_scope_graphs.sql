CREATE TABLE IF NOT EXISTS project_scope_graphs (
    project_id VARCHAR(64) NOT NULL,
    graph_version NUMERIC(20,0) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    content_sha256 VARCHAR(64) NOT NULL,
    graph_json BYTEA NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY(project_id,graph_version),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
    CHECK(graph_version > 0)
)
