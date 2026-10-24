CREATE TABLE recovery_observation_streams (
 stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 capture_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 monotonic_epoch VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 context_bytes BLOB NOT NULL,next_sequence BIGINT UNSIGNED NOT NULL,row_version BIGINT UNSIGNED NOT NULL,capture_closed SMALLINT NOT NULL DEFAULT 0,
 last_store_sequence BIGINT UNSIGNED NOT NULL,last_monotonic_nanos BIGINT UNSIGNED NOT NULL,
 checkpoint_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 consumer_retained_from BIGINT UNSIGNED NOT NULL DEFAULT 0,consumer_next_sequence BIGINT UNSIGNED NOT NULL DEFAULT 0,
 consumer_row_version BIGINT UNSIGNED NOT NULL DEFAULT 0,consumer_installation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL DEFAULT '',
 PRIMARY KEY(stream_id),UNIQUE KEY uq_recovery_observation_capture(project_id,node_id,capture_id),
 CHECK(next_sequence>0),CHECK(row_version>0),CHECK(capture_closed IN(0,1)),CHECK(OCTET_LENGTH(context_bytes) BETWEEN 1 AND 1024)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
