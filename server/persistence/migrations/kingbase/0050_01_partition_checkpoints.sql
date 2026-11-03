CREATE TABLE realtime_partition_checkpoints (
    project_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    partition_id VARCHAR(64) NOT NULL,
    plan_sha256 CHAR(64) NOT NULL,
    checkpoint_id CHAR(64) NOT NULL,
    row_version NUMERIC(20, 0) NOT NULL,
    record_bytes BYTEA NOT NULL,
    record_sha256 CHAR(64) NOT NULL,
    updated_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY (project_id, config_revision, node_id, partition_id),
    CONSTRAINT fk_partition_checkpoint_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_partition_checkpoint_revision FOREIGN KEY (config_revision) REFERENCES project_revisions(revision_id)
)
