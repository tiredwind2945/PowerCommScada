-- KingbaseES adapter input; real database verification remains required.
CREATE TABLE alarm_runtime_states (
    project_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    rule_id VARCHAR(64) NOT NULL,
    row_version NUMERIC(20, 0) NOT NULL,
    state_json BYTEA NOT NULL,
    commit_digest CHAR(64) NOT NULL,
    PRIMARY KEY (project_id, config_revision, rule_id),
    CONSTRAINT fk_alarm_state_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_alarm_state_rule FOREIGN KEY (config_revision, rule_id) REFERENCES project_alarm_rules(revision_id, rule_id),
    CONSTRAINT chk_alarm_state_version CHECK (row_version > 0 AND row_version < 18446744073709551615),
    CONSTRAINT chk_alarm_state_size CHECK (OCTET_LENGTH(state_json) BETWEEN 1 AND 98304)
)
