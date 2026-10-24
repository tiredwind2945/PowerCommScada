CREATE TABLE history_retention_commands (
 operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, action VARCHAR(16) NOT NULL,
 row_version BIGINT UNSIGNED NOT NULL, record_bytes LONGBLOB NOT NULL,
 PRIMARY KEY(operation_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(action IN ('configure','start','resume','cancel')),
 CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 33554432)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
