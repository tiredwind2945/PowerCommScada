ALTER TABLE project_publication_batch_nodes DROP CONSTRAINT chk_batch_input_format;
ALTER TABLE project_publication_batch_nodes ADD CONSTRAINT chk_batch_input_format CHECK (
    (partition_input_count IS NULL AND input_count IS NOT NULL)
    OR (partition_input_count IS NOT NULL AND partition_input_count BETWEEN 1 AND 200000 AND input_count IS NULL AND derived=0)
)
