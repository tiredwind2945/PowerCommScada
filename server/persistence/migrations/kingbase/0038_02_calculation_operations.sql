-- KingbaseES migration input; real database verification remains required.
CREATE TABLE project_calculation_operations (
    project_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    actor_user_id VARCHAR(64) NOT NULL,
    request_sha256 CHAR(64) NOT NULL,
    content_sha256 CHAR(64) NOT NULL,
    saved_config_row_version BIGINT NOT NULL,
    saved_revision_row_version BIGINT NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY (project_id, operation_id),
    CONSTRAINT fk_calc_op_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id),
    CONSTRAINT fk_calc_op_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_calc_op_versions CHECK (saved_config_row_version > 0 AND saved_revision_row_version > 0)
)
