CREATE TABLE history_retention_tasks (
 task_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, task_state VARCHAR(16) NOT NULL, next_eligible_at DATETIME(6) NOT NULL,
 row_version BIGINT UNSIGNED NOT NULL, record_bytes LONGBLOB NOT NULL,
 PRIMARY KEY(task_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(task_state IN ('prepared','running','blocked','cancelling','cancelled','completed','archived')),
 CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 33554432)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
