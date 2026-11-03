-- Migration definition requires validation on the target database.
ALTER TABLE project_publication_tasks ADD (artifact_format VARCHAR(16) DEFAULT 'legacy' NOT NULL, legacy_revision_id VARCHAR(64), legacy_node_id VARCHAR(64), bundle_revision_id VARCHAR(64), bundle_node_id VARCHAR(64))
