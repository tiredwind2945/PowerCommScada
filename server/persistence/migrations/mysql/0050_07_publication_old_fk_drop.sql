ALTER TABLE project_publication_tasks
    DROP FOREIGN KEY fk_publication_artifact,
    ADD CONSTRAINT fk_publication_legacy_artifact FOREIGN KEY (legacy_revision_id,legacy_node_id) REFERENCES project_node_runtime_artifacts(revision_id,node_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    ADD CONSTRAINT fk_publication_bundle_artifact FOREIGN KEY (bundle_revision_id,bundle_node_id) REFERENCES project_runtime_bundles(revision_id,node_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    ADD CONSTRAINT chk_publication_artifact_format CHECK (
        (artifact_format='legacy' AND legacy_revision_id IS NOT NULL AND legacy_node_id IS NOT NULL AND legacy_revision_id=revision_id AND legacy_node_id=node_id AND bundle_revision_id IS NULL AND bundle_node_id IS NULL)
        OR (artifact_format='bundle_v1' AND bundle_revision_id IS NOT NULL AND bundle_node_id IS NOT NULL AND bundle_revision_id=revision_id AND bundle_node_id=node_id AND legacy_revision_id IS NULL AND legacy_node_id IS NULL)
    )
