CREATE TABLE observation_mono_boundaries (
 boundary_id VARCHAR(64) PRIMARY KEY,
 stream_id VARCHAR(64) NOT NULL REFERENCES recovery_observation_streams(stream_id),
 next_sequence NUMERIC(20,0) NOT NULL CHECK(next_sequence>1),head_row_version NUMERIC(20,0) NOT NULL CHECK(head_row_version>0),
 checkpoint_bytes BYTEA NOT NULL CHECK(OCTET_LENGTH(checkpoint_bytes) BETWEEN 1 AND 16777216),checkpoint_sha256 CHAR(64) NOT NULL,
 anchor_bytes BYTEA NOT NULL,snapshot_bytes BYTEA NOT NULL,bound_to_anchor SMALLINT DEFAULT 0 NOT NULL CHECK(bound_to_anchor IN(0,1))
)
