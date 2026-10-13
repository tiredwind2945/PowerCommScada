-- DM adapter input; real database verification remains required.
CREATE TABLE alarm_recovery_anchors (
    ordinal BIGINT IDENTITY(1,1) NOT NULL,
    project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,anchor_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,event_stream_id VARCHAR(64) NOT NULL,
    anchor_json BLOB NOT NULL,anchor_sha256 VARBINARY(32) NOT NULL,record_bytes BLOB NOT NULL,record_sha256 VARBINARY(32) NOT NULL,
    PRIMARY KEY (project_id,node_id,anchor_id),UNIQUE (ordinal),
    FOREIGN KEY (project_id) REFERENCES projects(project_id),
    FOREIGN KEY (config_revision) REFERENCES project_revisions(revision_id)
)
