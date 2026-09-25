-- Future DM adapter input. Syntax and migration runner require real DB verification.
CREATE TABLE history_samples (
    project_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    instance_id VARCHAR(64) NOT NULL,
    stream_id VARCHAR(64) NOT NULL,
    session_epoch DECIMAL(20, 0) NOT NULL,
    sequence DECIMAL(20, 0) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    received_seconds BIGINT NOT NULL,
    received_nanos INT NOT NULL,
    sample_bytes BLOB NOT NULL,
    PRIMARY KEY (project_id, node_id, instance_id, stream_id, session_epoch, sequence),
    CONSTRAINT fk_history_samples_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id),
    CONSTRAINT ck_history_samples_received_nanos
        CHECK (received_nanos >= 0 AND received_nanos < 1000000000)
);
CREATE INDEX ix_history_samples_point_time
    ON history_samples (project_id, point_id, received_seconds, received_nanos)
