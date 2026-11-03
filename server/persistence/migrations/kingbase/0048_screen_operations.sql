CREATE TABLE IF NOT EXISTS project_screen_operations (
    project_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    actor_user_id VARCHAR(64) NOT NULL,
    request_sha256 VARCHAR(64) NOT NULL,
    result_json BYTEA NOT NULL,
    PRIMARY KEY(project_id, operation_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id)
)
