CREATE TABLE recovery_observation_boundaries (
 boundary_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,next_sequence BIGINT UNSIGNED NOT NULL,
 anchor_ordinal BIGINT UNSIGNED NOT NULL,boundary_json BLOB NOT NULL,
 boundary_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 PRIMARY KEY(boundary_id),UNIQUE KEY uq_recovery_observation_anchor(anchor_ordinal),
 FOREIGN KEY(stream_id) REFERENCES recovery_observation_streams(stream_id),
 FOREIGN KEY(anchor_ordinal) REFERENCES alarm_recovery_anchors(ordinal),
 CHECK(next_sequence>1),CHECK(OCTET_LENGTH(boundary_json) BETWEEN 1 AND 16384)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
