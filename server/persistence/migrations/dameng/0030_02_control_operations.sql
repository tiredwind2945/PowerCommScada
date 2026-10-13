-- DM migration input; real target database verification remains required.
CREATE TABLE project_control_operations (
    project_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    actor_id VARCHAR(64) NOT NULL,
    request_sha256 CHAR(64) NOT NULL,
    result_json BLOB NOT NULL,
    created_at TIMESTAMP(3) DEFAULT CURRENT_TIMESTAMP NOT NULL,
    PRIMARY KEY (project_id,operation_id),
    CONSTRAINT fk_ctrl_ops_proj FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_ctrl_ops_rev FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id)
)
