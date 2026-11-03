CREATE TABLE project_engineering_staged_rows (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    task_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_sequence INTEGER NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_name VARCHAR(200) NOT NULL,
    diff_status VARCHAR(32) NOT NULL,
    record_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY (project_id, task_id, row_sequence),
    UNIQUE (project_id, task_id, point_id),
    FOREIGN KEY (project_id, task_id) REFERENCES project_engineering_staging_tasks(project_id, task_id),
    CHECK (row_sequence > 0 AND row_sequence <= 200000)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
