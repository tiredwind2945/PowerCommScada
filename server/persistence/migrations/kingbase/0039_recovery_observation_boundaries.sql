CREATE TABLE recovery_observation_boundaries (
 boundary_id VARCHAR(64) NOT NULL,project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,config_revision VARCHAR(64) NOT NULL,
 stream_id VARCHAR(64) NOT NULL,next_sequence NUMERIC(20,0) NOT NULL,anchor_ordinal BIGINT NOT NULL,
 boundary_json BYTEA NOT NULL,boundary_sha256 VARCHAR(64) NOT NULL,PRIMARY KEY(boundary_id),UNIQUE(anchor_ordinal),
 FOREIGN KEY(stream_id) REFERENCES recovery_observation_streams(stream_id),FOREIGN KEY(anchor_ordinal) REFERENCES alarm_recovery_anchors(ordinal),
 CHECK(next_sequence>1),CHECK(OCTET_LENGTH(boundary_json) BETWEEN 1 AND 16384)
)
