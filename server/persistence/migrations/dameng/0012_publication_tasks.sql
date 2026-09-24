-- Future DM adapter input. Syntax and migration runner require real DB verification.
CREATE TABLE project_publication_tasks (
    publication_id VARCHAR(64) PRIMARY KEY,
    project_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    initiated_by VARCHAR(64) NOT NULL,
    expected_actual_revision VARCHAR(64) DEFAULT '' NOT NULL,
    source_row_version BIGINT NOT NULL,
    artifact_row_version BIGINT NOT NULL,
    model_sha256 CHAR(64) NOT NULL,
    activation_required SMALLINT NOT NULL,
    task_status VARCHAR(32) NOT NULL,
    row_version BIGINT NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    updated_at TIMESTAMP(6) NOT NULL,
    CONSTRAINT fk_publication_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id),
    CONSTRAINT fk_publication_artifact FOREIGN KEY (revision_id, node_id)
        REFERENCES project_node_runtime_artifacts(revision_id, node_id),
    CONSTRAINT chk_publication_versions CHECK (
        source_row_version > 0 AND artifact_row_version > 0 AND row_version > 0),
    CONSTRAINT chk_publication_activation CHECK (activation_required IN (0, 1)),
    CONSTRAINT chk_publication_status CHECK (task_status IN ('pending_authorization', 'expired'))
)
