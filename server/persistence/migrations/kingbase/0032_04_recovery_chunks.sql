CREATE TABLE recovery_chunks (
    generation_id VARCHAR(64) COLLATE "C" NOT NULL,
    record_ordinal NUMERIC(20,0) NOT NULL,
    participant_id VARCHAR(128) COLLATE "C" NOT NULL,
    record_bytes NUMERIC(20,0) NOT NULL,
    record_sha256 VARCHAR(64) COLLATE "C" NOT NULL,
    chunk_index INTEGER NOT NULL,
    chunk_count INTEGER NOT NULL,
    nonce BYTEA NOT NULL,
    ciphertext BYTEA NOT NULL,
    tag BYTEA NOT NULL,
    PRIMARY KEY (generation_id,record_ordinal,chunk_index),
    CONSTRAINT fk_recovery_chunk_generation FOREIGN KEY (generation_id) REFERENCES recovery_generations (generation_id),
    CONSTRAINT chk_recovery_chunk_ordinal CHECK (record_ordinal BETWEEN 1 AND 100000000),
    CONSTRAINT chk_recovery_chunk_record_bytes CHECK (record_bytes BETWEEN 1 AND 16777216),
    CONSTRAINT chk_recovery_chunk_indices CHECK (chunk_count BETWEEN 1 AND 16 AND chunk_index BETWEEN 1 AND chunk_count),
    CONSTRAINT chk_recovery_chunk_digest CHECK (CHAR_LENGTH(record_sha256)=64),
    CONSTRAINT chk_recovery_chunk_packet CHECK (OCTET_LENGTH(nonce)=12 AND OCTET_LENGTH(tag)=16 AND OCTET_LENGTH(ciphertext) BETWEEN 1 AND 1048576)
)
