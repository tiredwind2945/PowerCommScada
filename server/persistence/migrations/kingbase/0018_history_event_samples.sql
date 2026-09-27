CREATE TABLE IF NOT EXISTS history_event_samples (
    project_id VARCHAR(64) NOT NULL, node_id VARCHAR(64) NOT NULL, stream_id VARCHAR(64) NOT NULL,
    sequence DECIMAL(20,0) NOT NULL, event_id VARCHAR(64) NOT NULL, point_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL, received_seconds BIGINT NOT NULL, received_nanos INT NOT NULL,
    sample_bytes BYTEA NOT NULL,
    PRIMARY KEY (project_id,node_id,stream_id,sequence),
    UNIQUE (project_id,node_id,event_id),
    FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT ck_history_event_sequence CHECK (sequence >= 1 AND sequence < 18446744073709551615),
    CONSTRAINT ck_history_event_nanos CHECK (received_nanos >= 0 AND received_nanos < 1000000000)
)
