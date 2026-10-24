CREATE TABLE history_retention_producer_inputs (
 input_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, producer_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, producer_sequence BIGINT UNSIGNED NOT NULL, project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, input_state VARCHAR(16) NOT NULL,
 row_version BIGINT UNSIGNED NOT NULL, record_bytes LONGBLOB NOT NULL,
 PRIMARY KEY(input_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(producer_sequence>0),
 CHECK(input_state IN ('pending','committed','filtered','rejected','archived')),
 CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 33554432)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
