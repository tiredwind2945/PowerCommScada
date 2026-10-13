CREATE TABLE IF NOT EXISTS alarm_runtime_states (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    rule_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    state_json MEDIUMBLOB NOT NULL,
    commit_digest CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    PRIMARY KEY (project_id, config_revision, rule_id),
    CONSTRAINT fk_alarm_state_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_alarm_state_rule FOREIGN KEY (config_revision, rule_id)
        REFERENCES project_alarm_rules(revision_id, rule_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_alarm_state_version CHECK (row_version > 0),
    CONSTRAINT chk_alarm_state_size CHECK (OCTET_LENGTH(state_json) BETWEEN 1 AND 98304)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
