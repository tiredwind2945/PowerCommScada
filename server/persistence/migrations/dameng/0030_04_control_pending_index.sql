CREATE INDEX ix_ctrl_cmd_pending ON control_commands (project_id,archived,command_status,deadline_at)
