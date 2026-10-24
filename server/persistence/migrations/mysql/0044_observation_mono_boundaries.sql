CREATE TABLE observation_mono_boundaries (
 boundary_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 next_sequence BIGINT UNSIGNED NOT NULL,head_row_version BIGINT UNSIGNED NOT NULL,
 checkpoint_bytes LONGBLOB NOT NULL,checkpoint_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 anchor_bytes LONGBLOB NOT NULL,snapshot_bytes LONGBLOB NOT NULL,bound_to_anchor SMALLINT NOT NULL DEFAULT 0 CHECK(bound_to_anchor IN(0,1)),
 PRIMARY KEY(boundary_id),
 FOREIGN KEY(stream_id) REFERENCES recovery_observation_streams(stream_id),
 CHECK(next_sequence>1),CHECK(head_row_version>0),CHECK(OCTET_LENGTH(checkpoint_bytes) BETWEEN 1 AND 16777216)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
