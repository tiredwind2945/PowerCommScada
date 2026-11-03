CREATE TABLE project_runtime_bundles (
    revision_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    project_id VARCHAR(64) NOT NULL,
    source_row_version NUMERIC(20, 0) NOT NULL,
    row_version NUMERIC(20, 0) NOT NULL,
    plan_bytes BYTEA NOT NULL,
    plan_sha256 CHAR(64) NOT NULL,
    manifest_bytes BYTEA NOT NULL,
    manifest_sha256 CHAR(64) NOT NULL,
    updated_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY (revision_id,node_id),
    CONSTRAINT fk_runtime_bundle_revision FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT fk_runtime_bundle_project FOREIGN KEY (project_id) REFERENCES projects(project_id)
)
