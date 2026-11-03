CREATE TABLE IF NOT EXISTS report_tasks (
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, actor_user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 request_hash VARCHAR(64) NOT NULL, state VARCHAR(16) NOT NULL, task_bytes MEDIUMBLOB NOT NULL,
 PRIMARY KEY(project_id,operation_id),
 INDEX idx_report_state(state),
 INDEX idx_report_owner(project_id,actor_user_id,operation_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
