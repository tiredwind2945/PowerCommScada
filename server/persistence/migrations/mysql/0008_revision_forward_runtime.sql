ALTER TABLE project_revisions
    ADD COLUMN forward_runtime_model MEDIUMBLOB NULL,
    ADD COLUMN forward_runtime_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    ADD COLUMN forward_runtime_source_row_version BIGINT UNSIGNED NULL,
    ADD CONSTRAINT chk_project_revision_forward_runtime CHECK (
        (forward_runtime_model IS NULL AND forward_runtime_sha256 IS NULL
         AND forward_runtime_source_row_version IS NULL)
        OR (forward_runtime_model IS NOT NULL AND forward_runtime_sha256 IS NOT NULL
            AND forward_runtime_source_row_version > 0)
    )
