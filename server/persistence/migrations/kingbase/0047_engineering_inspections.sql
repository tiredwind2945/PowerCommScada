-- Durable bounded input inspection; never activates or generates model data.
CREATE TABLE project_engineering_inspections (
    project_id VARCHAR(64) NOT NULL,
    task_id VARCHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    record_json BYTEA NOT NULL,
    PRIMARY KEY (project_id, task_id),
    CONSTRAINT fk_engineering_inspection_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT chk_engineering_inspection_version CHECK (row_version > 0)
)
