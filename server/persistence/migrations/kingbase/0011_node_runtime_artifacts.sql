-- Future KingbaseES adapter input. Syntax and migration runner require real DB verification.
CREATE TABLE project_node_runtime_artifacts (
    revision_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    source_row_version BIGINT NOT NULL,
    model_json BYTEA NOT NULL,
    model_sha256 CHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    updated_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY (revision_id, node_id),
    CONSTRAINT fk_node_runtime_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_node_runtime_versions CHECK (
        source_row_version > 0 AND row_version > 0),
    CONSTRAINT chk_node_runtime_model_size CHECK (
        OCTET_LENGTH(model_json) BETWEEN 1 AND 8388608)
)
