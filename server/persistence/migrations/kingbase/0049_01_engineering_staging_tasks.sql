CREATE TABLE project_engineering_staging_tasks (
    project_id VARCHAR(64) NOT NULL,
    task_id VARCHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    record_json BYTEA NOT NULL,
    PRIMARY KEY (project_id, task_id),
    FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CHECK (row_version > 0)
)
