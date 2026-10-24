-- KingbaseES input; real database verification remains required.
ALTER TABLE recovery_chunks
    DROP CONSTRAINT chk_recovery_chunk_record_bytes,
    DROP CONSTRAINT chk_recovery_chunk_indices,
    ADD CONSTRAINT chk_recovery_chunk_record_bytes CHECK (record_bytes BETWEEN 1 AND 201326592),
    ADD CONSTRAINT chk_recovery_chunk_indices CHECK (chunk_count BETWEEN 1 AND 192 AND chunk_index BETWEEN 1 AND chunk_count)
