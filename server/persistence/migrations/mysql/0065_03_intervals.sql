CREATE TABLE IF NOT EXISTS equipment_statistics_intervals (
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, run_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, equipment_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, signal_role VARCHAR(8) NOT NULL,
 from_ns BIGINT NOT NULL, through_ns BIGINT NOT NULL, duration_ns DECIMAL(20,0) NOT NULL,
 signal_state VARCHAR(8) NOT NULL, unknown_reason VARCHAR(128) NOT NULL,
 from_sequence BIGINT NOT NULL, through_sequence BIGINT NOT NULL,
 PRIMARY KEY(project_id,run_id,equipment_id,signal_role,from_ns),
 CHECK(signal_role IN ('running','fault')), CHECK(signal_state IN ('active','inactive','unknown')),
 CHECK(from_ns>=0 AND through_ns>from_ns), CHECK(duration_ns>=0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
