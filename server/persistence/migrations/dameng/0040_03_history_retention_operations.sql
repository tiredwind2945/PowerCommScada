CREATE TABLE history_retention_operations (
    project_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    actor_id VARCHAR(64) NOT NULL,
    operation_state VARCHAR(16) NOT NULL,
    record_bytes BLOB NOT NULL,
    PRIMARY KEY(project_id,operation_id),
    CONSTRAINT ck_hist_retention_op_state CHECK(operation_state IN ('planned','completed','archived')),
    CONSTRAINT ck_hist_retention_op_key CHECK(LENGTH(project_id)>0 AND LENGTH(operation_id)>0 AND LENGTH(actor_id)>0)
)
