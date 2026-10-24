ALTER TABLE project_alarm_rules
    MODIFY node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    MODIFY binding_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    MODIFY channel_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL
