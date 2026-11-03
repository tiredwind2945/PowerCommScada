CREATE TABLE report_audit (
 audit_id VARCHAR(64) NOT NULL PRIMARY KEY, project_id VARCHAR(64) NOT NULL, operation_id VARCHAR(64) NOT NULL,
 actor_user_id VARCHAR(64) NOT NULL, action VARCHAR(32) NOT NULL, created_at VARCHAR(40) NOT NULL
)
