CREATE TABLE project_publication_batch_nodes (
    batch_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    publication_id VARCHAR(64) NOT NULL UNIQUE,
    input_count BIGINT NOT NULL,
    derived SMALLINT NOT NULL,
    applied_proof BYTEA NULL,
    ready_proof BYTEA NULL,
    row_version BIGINT NOT NULL,
    PRIMARY KEY(batch_id,node_id),
    FOREIGN KEY(batch_id) REFERENCES project_publication_batches(batch_id),
    FOREIGN KEY(publication_id) REFERENCES project_publication_tasks(publication_id),
    CHECK(input_count BETWEEN 0 AND 4096 AND derived IN (0,1) AND row_version>0),
    CHECK(input_count>0 OR derived=1)
)
