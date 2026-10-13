-- KingbaseES adapter input; real database verification remains required.
CREATE TABLE project_alarm_rules (
    revision_id VARCHAR(64) NOT NULL,
    rule_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    rule_version VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    binding_id VARCHAR(64) NOT NULL,
    channel_id VARCHAR(64) NOT NULL,
    enabled SMALLINT NOT NULL,
    row_version BIGINT NOT NULL,
    conditions_json BYTEA NOT NULL,
    PRIMARY KEY (revision_id, rule_id),
    CONSTRAINT fk_alarm_rule_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_alarm_rule_enabled CHECK (enabled IN (0, 1)),
    CONSTRAINT chk_alarm_rule_row_version CHECK (row_version > 0),
    CONSTRAINT chk_alarm_rule_size CHECK (OCTET_LENGTH(conditions_json) BETWEEN 1 AND 8192)
)
