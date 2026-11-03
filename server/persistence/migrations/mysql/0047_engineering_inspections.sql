-- Durable bounded input inspection; never activates or generates model data.
CREATE TABLE IF NOT EXISTS project_engineering_inspections (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    task_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    record_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY (project_id, task_id),
    CONSTRAINT fk_engineering_inspection_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT chk_engineering_inspection_version CHECK (row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
