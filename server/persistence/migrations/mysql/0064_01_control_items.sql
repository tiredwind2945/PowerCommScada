CREATE TABLE IF NOT EXISTS project_control_items (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    item_kind VARCHAR(8) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    item_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    equipment_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    item_ordinal INTEGER NOT NULL,
    record_json MEDIUMBLOB NOT NULL,
    record_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    PRIMARY KEY (revision_id,item_kind,item_id),
    CONSTRAINT uq_ctrl_item_order UNIQUE (revision_id,item_kind,item_ordinal),
    CONSTRAINT fk_ctrl_item_set FOREIGN KEY (revision_id) REFERENCES project_control_targets(revision_id),
    CONSTRAINT chk_ctrl_item_kind CHECK (item_kind IN ('target','scene')),
    CONSTRAINT chk_ctrl_item_order CHECK (item_ordinal >= 0 AND item_ordinal < 2147483647),
    CONSTRAINT chk_ctrl_item_size CHECK (OCTET_LENGTH(record_json) BETWEEN 1 AND 32768)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
