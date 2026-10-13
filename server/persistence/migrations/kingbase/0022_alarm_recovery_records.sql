-- KingbaseES adapter input; real database verification remains required.
CREATE TABLE alarm_recovery_records (
    ordinal BIGINT GENERATED ALWAYS AS IDENTITY,
    record_id VARCHAR(64) NOT NULL,
    project_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    stream_id VARCHAR(64) NOT NULL,
    sequence NUMERIC(20,0) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    record_kind VARCHAR(16) NOT NULL,
    rule_id VARCHAR(64) NULL,
    rule_fingerprint VARCHAR(64) NULL,
    record_json BYTEA NOT NULL,
    PRIMARY KEY (record_id),
    UNIQUE (ordinal),
    CONSTRAINT fk_alarm_recovery_input FOREIGN KEY (project_id,node_id,stream_id,sequence)
        REFERENCES event_inputs(project_id,node_id,stream_id,sequence),
    CONSTRAINT chk_alarm_recovery_kind CHECK (record_kind IN ('transition','gap')),
    CONSTRAINT chk_alarm_recovery_size CHECK (OCTET_LENGTH(record_json) BETWEEN 1 AND 131072)
)
