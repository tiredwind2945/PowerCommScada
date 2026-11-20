CREATE TABLE project_control_items (
    revision_id VARCHAR(64) NOT NULL,
    item_kind VARCHAR(8) NOT NULL,
    item_id VARCHAR(64) NOT NULL,
    equipment_id VARCHAR(64) NOT NULL,
    item_ordinal INTEGER NOT NULL,
    record_json BYTEA NOT NULL,
    record_sha256 CHAR(64) NOT NULL,
    PRIMARY KEY (revision_id,item_kind,item_id),
    CONSTRAINT uq_ctrl_item_order UNIQUE (revision_id,item_kind,item_ordinal),
    CONSTRAINT fk_ctrl_item_set FOREIGN KEY (revision_id) REFERENCES project_control_targets(revision_id),
    CONSTRAINT chk_ctrl_item_kind CHECK (item_kind IN ('target','scene')),
    CONSTRAINT chk_ctrl_item_order CHECK (item_ordinal >= 0 AND item_ordinal < 2147483647),
    CONSTRAINT chk_ctrl_item_size CHECK (OCTET_LENGTH(record_json) BETWEEN 1 AND 32768)
)
