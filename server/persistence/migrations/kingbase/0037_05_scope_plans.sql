CREATE TABLE IF NOT EXISTS project_scope_plans (
    project_id VARCHAR(64) NOT NULL,
    plan_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    publication_id VARCHAR(64) NULL,
    row_version NUMERIC(20,0) NOT NULL,
    plan_json BYTEA NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    expires_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY(project_id,plan_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
    CHECK(row_version > 0),
    CHECK(expires_at > created_at)
)
