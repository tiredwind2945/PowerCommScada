CREATE TABLE IF NOT EXISTS event_inputs (
    project_id VARCHAR(64) NOT NULL, node_id VARCHAR(64) NOT NULL, stream_id VARCHAR(64) NOT NULL,
    sequence DECIMAL(20,0) NOT NULL, event_id VARCHAR(64) NOT NULL, event_bytes BYTEA NOT NULL,
    PRIMARY KEY (project_id,node_id,stream_id,sequence),
    UNIQUE (project_id,node_id,event_id),
    FOREIGN KEY (project_id,node_id,stream_id) REFERENCES event_input_streams(project_id,node_id,stream_id)
)
