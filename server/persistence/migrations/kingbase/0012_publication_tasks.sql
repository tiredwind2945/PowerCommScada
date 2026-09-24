-- Future KingbaseES adapter input. Syntax and migration runner require real DB verification.
CREATE TABLE project_publication_tasks (
    publication_id VARCHAR(64) PRIMARY KEY,
    project_id VARCHAR(64) NOT NULL REFERENCES projects(project_id),
    revision_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    initiated_by VARCHAR(64) NOT NULL,
    expected_actual_revision VARCHAR(64) NOT NULL DEFAULT '',
    source_row_version BIGINT NOT NULL CHECK (source_row_version > 0),
    artifact_row_version BIGINT NOT NULL CHECK (artifact_row_version > 0),
    model_sha256 CHAR(64) NOT NULL,
    activation_required SMALLINT NOT NULL CHECK (activation_required IN (0, 1)),
    task_status VARCHAR(32) NOT NULL CHECK (task_status IN ('pending_authorization', 'expired')),
    row_version BIGINT NOT NULL CHECK (row_version > 0),
    created_at TIMESTAMP(6) NOT NULL,
    updated_at TIMESTAMP(6) NOT NULL,
    CONSTRAINT fk_publication_artifact FOREIGN KEY (revision_id, node_id)
        REFERENCES project_node_runtime_artifacts(revision_id, node_id)
);
CREATE INDEX idx_publication_project_status
    ON project_publication_tasks(project_id, task_status)
