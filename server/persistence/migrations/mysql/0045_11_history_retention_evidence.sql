CREATE TABLE history_retention_evidence (
 evidence_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, target_key VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, sequence BIGINT UNSIGNED NOT NULL, chunk_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 row_version BIGINT UNSIGNED NOT NULL, record_bytes LONGBLOB NOT NULL,
 PRIMARY KEY(evidence_id),
 UNIQUE(target_key,sequence),CHECK(sequence>0),CHECK(row_version>0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
