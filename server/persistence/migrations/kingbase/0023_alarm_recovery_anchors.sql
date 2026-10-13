-- KingbaseES adapter input; real database verification remains required.
CREATE TABLE alarm_recovery_anchors (
    ordinal BIGINT GENERATED ALWAYS AS IDENTITY,
    project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,anchor_id VARCHAR(64) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,event_stream_id VARCHAR(64) NOT NULL,
    anchor_json BYTEA NOT NULL,anchor_sha256 BYTEA NOT NULL,record_bytes BYTEA NOT NULL,record_sha256 BYTEA NOT NULL,
    PRIMARY KEY (project_id,node_id,anchor_id),UNIQUE (ordinal),
    FOREIGN KEY (project_id) REFERENCES projects(project_id),
    FOREIGN KEY (config_revision) REFERENCES project_revisions(revision_id),
    CHECK (OCTET_LENGTH(anchor_json) BETWEEN 1 AND 16384),
    CHECK (OCTET_LENGTH(record_bytes) BETWEEN 1 AND 14680064),CHECK (OCTET_LENGTH(record_sha256)=32)
)
