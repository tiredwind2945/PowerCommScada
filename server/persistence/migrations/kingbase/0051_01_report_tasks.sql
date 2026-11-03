CREATE TABLE IF NOT EXISTS report_tasks (
 project_id VARCHAR(64) NOT NULL, operation_id VARCHAR(64) NOT NULL, actor_user_id VARCHAR(64) NOT NULL,
 request_hash VARCHAR(64) NOT NULL, state VARCHAR(16) NOT NULL, task_bytes BYTEA NOT NULL,
 PRIMARY KEY(project_id,operation_id)
)
