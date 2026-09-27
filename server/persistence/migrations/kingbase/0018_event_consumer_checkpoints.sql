CREATE TABLE IF NOT EXISTS event_consumer_checkpoints (
    project_id VARCHAR(64) NOT NULL, node_id VARCHAR(64) NOT NULL, stream_id VARCHAR(64) NOT NULL,
    consumer_id VARCHAR(64) NOT NULL, next_sequence DECIMAL(20,0) NOT NULL, row_version DECIMAL(20,0) NOT NULL,
    state_bytes BYTEA NOT NULL,
    PRIMARY KEY (project_id,node_id,stream_id,consumer_id),
    FOREIGN KEY (project_id,node_id,stream_id) REFERENCES event_input_streams(project_id,node_id,stream_id),
    CONSTRAINT ck_event_consumer_sequence CHECK (next_sequence >= 1 AND next_sequence <= 18446744073709551615),
    CONSTRAINT ck_event_consumer_version CHECK (row_version >= 1 AND row_version <= 18446744073709551615)
)
