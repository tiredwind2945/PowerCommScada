-- KingbaseES input; real database verification remains required.
CREATE TABLE project_engineering_operations (
    project_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    actor_user_id VARCHAR(64) NOT NULL,
    action VARCHAR(16) NOT NULL,
    request_sha256 CHAR(64) NOT NULL,
    setup_row_version BIGINT NOT NULL,
    revision_row_version BIGINT NOT NULL,
    created_at TIMESTAMP NOT NULL,
    PRIMARY KEY (project_id,operation_id),
    CONSTRAINT fk_engineering_operation_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_engineering_operation_revision FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_engineering_operation_action CHECK (action IN ('initialize','save','generate')),
    CONSTRAINT chk_engineering_operation_versions CHECK (setup_row_version > 0 AND revision_row_version > 0)
)
