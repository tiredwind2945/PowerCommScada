ALTER TABLE project_publication_tasks
    ADD COLUMN artifact_format VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL DEFAULT 'legacy',
    ADD COLUMN legacy_revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    ADD COLUMN legacy_node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    ADD COLUMN bundle_revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    ADD COLUMN bundle_node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL
