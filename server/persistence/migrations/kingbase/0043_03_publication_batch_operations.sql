CREATE TABLE project_publication_batch_operations (
    project_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    batch_id VARCHAR(64) NOT NULL,
    actor_id VARCHAR(64) NOT NULL,
    request_sha256 CHAR(64) NOT NULL,
    action VARCHAR(32) NOT NULL,
    receipt_json BYTEA NOT NULL,
    created_at TIMESTAMP NOT NULL,
    PRIMARY KEY(project_id,operation_id),
    FOREIGN KEY(batch_id) REFERENCES project_publication_batches(batch_id)
)
