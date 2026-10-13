-- DM adapter input; real database verification remains required.
CREATE TABLE alarm_recovery_checkpoints (
    checkpoint_id VARCHAR(64) NOT NULL,anchor_ordinal BIGINT NOT NULL,
    project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,config_revision VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,rule_id VARCHAR(64) NOT NULL,rule_fingerprint VARCHAR(64) NOT NULL,
    runtime_row_version DECIMAL(20,0) NOT NULL,record_json BLOB NOT NULL,record_sha256 VARBINARY(32) NOT NULL,
    PRIMARY KEY (checkpoint_id),UNIQUE (anchor_ordinal,rule_id),
    FOREIGN KEY (anchor_ordinal) REFERENCES alarm_recovery_anchors(ordinal),
    FOREIGN KEY (config_revision,rule_id) REFERENCES project_alarm_rules(revision_id,rule_id),CHECK (runtime_row_version>0)
)
