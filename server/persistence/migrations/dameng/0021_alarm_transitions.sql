-- DM adapter input; real database verification remains required.
CREATE TABLE alarm_transitions (
    ordinal BIGINT IDENTITY(1, 1) NOT NULL,
    transition_id VARCHAR(64) NOT NULL,
    project_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    rule_id VARCHAR(64) NOT NULL,
    transition_json BLOB NOT NULL,
    PRIMARY KEY (transition_id),
    UNIQUE (ordinal),
    CONSTRAINT fk_alarm_transition_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_alarm_transition_rule FOREIGN KEY (config_revision, rule_id) REFERENCES project_alarm_rules(revision_id, rule_id)
)
