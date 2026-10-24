CREATE TABLE observation_mono_heads (
 stream_id VARCHAR(64) PRIMARY KEY REFERENCES recovery_observation_streams(stream_id),
 project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,config_revision VARCHAR(64) NOT NULL,
 next_sequence NUMBER(20,0) NOT NULL CHECK(next_sequence>1),row_version NUMBER(20,0) NOT NULL CHECK(row_version>0),
 checkpoint_bytes BLOB NOT NULL,checkpoint_sha256 CHAR(64) NOT NULL
)
