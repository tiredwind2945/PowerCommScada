CREATE TABLE history_retention_chunks (
 chunk_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, task_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, ordinal BIGINT NOT NULL, chunk_state VARCHAR(16) NOT NULL,
 row_version BIGINT UNSIGNED NOT NULL, record_bytes LONGBLOB NOT NULL,
 PRIMARY KEY(chunk_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(ordinal BETWEEN 1 AND 4096),
 CHECK(chunk_state IN ('prepared','committed','cancelled','archived')),
 CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 33554432)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
