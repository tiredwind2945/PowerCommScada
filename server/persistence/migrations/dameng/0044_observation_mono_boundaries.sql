CREATE TABLE observation_mono_boundaries (
 boundary_id VARCHAR(64) PRIMARY KEY,
 stream_id VARCHAR(64) NOT NULL REFERENCES recovery_observation_streams(stream_id),
 next_sequence NUMBER(20,0) NOT NULL CHECK(next_sequence>1),head_row_version NUMBER(20,0) NOT NULL CHECK(head_row_version>0),
 checkpoint_bytes BLOB NOT NULL,checkpoint_sha256 CHAR(64) NOT NULL,
 anchor_bytes BLOB NOT NULL,snapshot_bytes BLOB NOT NULL,bound_to_anchor SMALLINT DEFAULT 0 NOT NULL CHECK(bound_to_anchor IN(0,1))
)
