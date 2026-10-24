CREATE TABLE observation_mono_heads (
 stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 next_sequence BIGINT UNSIGNED NOT NULL,row_version BIGINT UNSIGNED NOT NULL,
 checkpoint_bytes LONGBLOB NOT NULL,checkpoint_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 PRIMARY KEY(stream_id),FOREIGN KEY(stream_id) REFERENCES recovery_observation_streams(stream_id),
 CHECK(next_sequence>1),CHECK(row_version>0),CHECK(OCTET_LENGTH(checkpoint_bytes) BETWEEN 1 AND 16777216)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
