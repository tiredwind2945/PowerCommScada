CREATE TABLE IF NOT EXISTS event_input_streams (
    project_id VARCHAR(64) NOT NULL, node_id VARCHAR(64) NOT NULL, stream_id VARCHAR(64) NOT NULL,
    next_sequence DECIMAL(20,0) NOT NULL, checkpoint_id VARCHAR(64) NOT NULL,
    PRIMARY KEY (project_id,node_id,stream_id),
    FOREIGN KEY (project_id) REFERENCES projects(project_id)
)
