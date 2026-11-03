-- Migration definition requires validation on the target database.
ALTER TABLE project_publication_tasks ADD COLUMN artifact_format VARCHAR(16) NOT NULL DEFAULT 'legacy', ADD COLUMN legacy_revision_id VARCHAR(64), ADD COLUMN legacy_node_id VARCHAR(64), ADD COLUMN bundle_revision_id VARCHAR(64), ADD COLUMN bundle_node_id VARCHAR(64)
