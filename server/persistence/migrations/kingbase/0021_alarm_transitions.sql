-- KingbaseES adapter input; real database verification remains required.
CREATE TABLE alarm_transitions (
    ordinal BIGINT GENERATED ALWAYS AS IDENTITY,
    transition_id VARCHAR(64) NOT NULL,
    project_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    rule_id VARCHAR(64) NOT NULL,
    transition_json BYTEA NOT NULL,
    PRIMARY KEY (transition_id),
    UNIQUE (ordinal),
    CONSTRAINT fk_alarm_transition_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_alarm_transition_rule FOREIGN KEY (config_revision, rule_id) REFERENCES project_alarm_rules(revision_id, rule_id),
    CONSTRAINT chk_alarm_transition_size CHECK (OCTET_LENGTH(transition_json) BETWEEN 1 AND 131072)
)
