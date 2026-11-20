CREATE TABLE IF NOT EXISTS equipment_statistics_batches (
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, run_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 from_sequence BIGINT NOT NULL, next_sequence BIGINT NOT NULL, result_version BIGINT NOT NULL,
 input_sha256 VARCHAR(64) NOT NULL, input_bytes MEDIUMBLOB NOT NULL,
 PRIMARY KEY(project_id,run_id,node_id,stream_id,from_sequence),
 CHECK(from_sequence>0), CHECK(next_sequence>from_sequence), CHECK(result_version>0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
