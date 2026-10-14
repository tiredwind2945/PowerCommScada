CREATE TABLE IF NOT EXISTS recovery_chunks (
    generation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_ordinal BIGINT UNSIGNED NOT NULL,
    participant_id VARCHAR(128) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_bytes BIGINT UNSIGNED NOT NULL,
    record_sha256 VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    chunk_index INTEGER NOT NULL,
    chunk_count INTEGER NOT NULL,
    nonce VARBINARY(12) NOT NULL,
    ciphertext LONGBLOB NOT NULL,
    tag VARBINARY(16) NOT NULL,
    PRIMARY KEY (generation_id,record_ordinal,chunk_index),
    CONSTRAINT fk_recovery_chunk_generation FOREIGN KEY (generation_id) REFERENCES recovery_generations (generation_id),
    CONSTRAINT chk_recovery_chunk_ordinal CHECK (record_ordinal BETWEEN 1 AND 100000000),
    CONSTRAINT chk_recovery_chunk_record_bytes CHECK (record_bytes BETWEEN 1 AND 16777216),
    CONSTRAINT chk_recovery_chunk_indices CHECK (chunk_count BETWEEN 1 AND 16 AND chunk_index BETWEEN 1 AND chunk_count),
    CONSTRAINT chk_recovery_chunk_digest CHECK (CHAR_LENGTH(record_sha256)=64),
    CONSTRAINT chk_recovery_chunk_packet CHECK (OCTET_LENGTH(nonce)=12 AND OCTET_LENGTH(tag)=16 AND OCTET_LENGTH(ciphertext) BETWEEN 1 AND 1048576)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
