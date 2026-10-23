CREATE TABLE IF NOT EXISTS project_scope_operations (
    project_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    actor_user_id VARCHAR(64) NOT NULL,
    request_sha256 VARCHAR(64) NOT NULL,
    receipt_json BYTEA NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY(project_id,operation_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id)
)
