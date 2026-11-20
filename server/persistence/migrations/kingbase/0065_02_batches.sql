CREATE TABLE IF NOT EXISTS equipment_statistics_batches (
 project_id VARCHAR(64) NOT NULL, run_id VARCHAR(64) NOT NULL, node_id VARCHAR(64) NOT NULL, stream_id VARCHAR(64) NOT NULL,
 from_sequence BIGINT NOT NULL, next_sequence BIGINT NOT NULL, result_version BIGINT NOT NULL,
 input_sha256 VARCHAR(64) NOT NULL, input_bytes BYTEA NOT NULL,
 PRIMARY KEY(project_id,run_id,node_id,stream_id,from_sequence),
 CHECK(from_sequence>0), CHECK(next_sequence>from_sequence), CHECK(result_version>0)
)
