CREATE TABLE observation_mono_heads (
 stream_id VARCHAR(64) PRIMARY KEY REFERENCES recovery_observation_streams(stream_id),
 project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,config_revision VARCHAR(64) NOT NULL,
 next_sequence NUMERIC(20,0) NOT NULL CHECK(next_sequence>1),row_version NUMERIC(20,0) NOT NULL CHECK(row_version>0),
 checkpoint_bytes BYTEA NOT NULL CHECK(OCTET_LENGTH(checkpoint_bytes) BETWEEN 1 AND 16777216),checkpoint_sha256 CHAR(64) NOT NULL
)
