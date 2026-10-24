CREATE TABLE IF NOT EXISTS history_retention_operations (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    operation_state VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY(project_id,operation_id),
    CONSTRAINT ck_hist_retention_op_state CHECK(operation_state IN ('planned','completed','archived')),
    CONSTRAINT ck_hist_retention_op_key CHECK(LENGTH(project_id)>0 AND LENGTH(operation_id)>0 AND LENGTH(actor_id)>0),
    CONSTRAINT ck_hist_retention_operations_bytes CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 393216)
) ENGINE=InnoDB
