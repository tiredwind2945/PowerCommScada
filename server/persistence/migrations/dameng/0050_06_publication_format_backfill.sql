-- Migration definition requires validation on the target database.
UPDATE project_publication_tasks SET legacy_revision_id=revision_id,legacy_node_id=node_id WHERE artifact_format='legacy'
