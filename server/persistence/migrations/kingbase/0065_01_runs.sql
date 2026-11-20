CREATE TABLE IF NOT EXISTS equipment_statistics_runs (
 project_id VARCHAR(64) NOT NULL, run_id VARCHAR(64) NOT NULL, revision_id VARCHAR(64) NOT NULL,
 plan_sha256 VARCHAR(64) NOT NULL, enabled_from_ns BIGINT NOT NULL,
 row_version BIGINT NOT NULL, plan_bytes BYTEA NOT NULL, checkpoint_bytes BYTEA NOT NULL,
 PRIMARY KEY(project_id,run_id), CHECK(row_version>0), CHECK(enabled_from_ns>=0)
)
