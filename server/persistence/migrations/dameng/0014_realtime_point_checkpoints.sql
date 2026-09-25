-- Future DM adapter input. Syntax and migration runner require real DB verification.
CREATE TABLE realtime_point_checkpoints (
    project_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    checkpoint_id CHAR(64) NOT NULL,
    next_sequence DECIMAL(20, 0) NOT NULL,
    snapshot_bytes BLOB NOT NULL,
    updated_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY (project_id, node_id),
    CONSTRAINT fk_realtime_checkpoint_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id)
)
