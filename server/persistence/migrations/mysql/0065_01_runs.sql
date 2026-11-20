CREATE TABLE IF NOT EXISTS equipment_statistics_runs (
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, run_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 plan_sha256 VARCHAR(64) NOT NULL, enabled_from_ns BIGINT NOT NULL,
 row_version BIGINT NOT NULL, plan_bytes MEDIUMBLOB NOT NULL, checkpoint_bytes MEDIUMBLOB NOT NULL,
 PRIMARY KEY(project_id,run_id), CHECK(row_version>0), CHECK(enabled_from_ns>=0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
