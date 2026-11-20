CREATE TABLE IF NOT EXISTS equipment_statistics_totals (
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, equipment_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, signal_role VARCHAR(8) NOT NULL, day_key VARCHAR(10) NOT NULL,
 active_ns DECIMAL(20,0) NOT NULL, inactive_ns DECIMAL(20,0) NOT NULL, unknown_ns DECIMAL(20,0) NOT NULL,
 activations DECIMAL(20,0) NOT NULL, deactivations DECIMAL(20,0) NOT NULL,
 PRIMARY KEY(project_id,equipment_id,signal_role,day_key),
 CHECK(signal_role IN ('running','fault')),
 CHECK(active_ns>=0 AND inactive_ns>=0 AND unknown_ns>=0 AND activations>=0 AND deactivations>=0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
