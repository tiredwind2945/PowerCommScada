CREATE TABLE IF NOT EXISTS project_runtime_bundle_blocks (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    block_index INTEGER NOT NULL,
    block_bytes LONGBLOB NOT NULL,
    block_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    PRIMARY KEY (revision_id,node_id,block_index),
    CONSTRAINT fk_runtime_bundle_block FOREIGN KEY (revision_id,node_id) REFERENCES project_runtime_bundles(revision_id,node_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
