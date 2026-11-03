CREATE TABLE project_runtime_bundle_blocks (
    revision_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    block_index INTEGER NOT NULL,
    block_bytes BYTEA NOT NULL,
    block_sha256 CHAR(64) NOT NULL,
    PRIMARY KEY (revision_id,node_id,block_index),
    CONSTRAINT fk_runtime_bundle_block FOREIGN KEY (revision_id,node_id) REFERENCES project_runtime_bundles(revision_id,node_id)
)
