ALTER TABLE project_alarm_rules
    ALTER COLUMN node_id DROP NOT NULL,
    ALTER COLUMN binding_id DROP NOT NULL,
    ALTER COLUMN channel_id DROP NOT NULL
