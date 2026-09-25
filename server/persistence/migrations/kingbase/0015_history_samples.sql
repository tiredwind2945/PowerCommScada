-- Future KingbaseES adapter input. Syntax and migration runner require real DB verification.
CREATE TABLE history_samples (
    project_id VARCHAR(64) NOT NULL REFERENCES projects(project_id),
    node_id VARCHAR(64) NOT NULL,
    instance_id VARCHAR(64) NOT NULL,
    stream_id VARCHAR(64) NOT NULL,
    session_epoch NUMERIC(20, 0) NOT NULL,
    sequence NUMERIC(20, 0) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    received_seconds BIGINT NOT NULL,
    received_nanos INTEGER NOT NULL CHECK (received_nanos >= 0 AND received_nanos < 1000000000),
    sample_bytes BYTEA NOT NULL,
    PRIMARY KEY (project_id, node_id, instance_id, stream_id, session_epoch, sequence)
);
CREATE INDEX ix_history_samples_point_time
    ON history_samples (project_id, point_id, received_seconds, received_nanos)
