CREATE TABLE IF NOT EXISTS history_retention_pins (
    pin_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    pin_state VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY(pin_id),
    KEY idx_hist_retention_pins(project_id,pin_state),
    CONSTRAINT ck_hist_retention_pin_state CHECK(pin_state IN ('active','released','archived')),
    CONSTRAINT ck_hist_retention_pin_key CHECK(LENGTH(pin_id)>0 AND LENGTH(project_id)>0),
    CONSTRAINT ck_hist_retention_pins_bytes CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 393216)
) ENGINE=InnoDB
