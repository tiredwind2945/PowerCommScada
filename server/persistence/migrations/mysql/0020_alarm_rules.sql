CREATE TABLE IF NOT EXISTS project_alarm_rules (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    rule_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    rule_version VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    binding_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    channel_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    enabled TINYINT NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    conditions_json BLOB NOT NULL,
    PRIMARY KEY (revision_id, rule_id),
    INDEX idx_alarm_rule_point (revision_id, point_id),
    INDEX idx_alarm_rule_channel (revision_id, channel_id),
    CONSTRAINT fk_alarm_rule_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_alarm_rule_enabled CHECK (enabled IN (0, 1)),
    CONSTRAINT chk_alarm_rule_row_version CHECK (row_version > 0),
    CONSTRAINT chk_alarm_rule_size CHECK (OCTET_LENGTH(conditions_json) BETWEEN 1 AND 8192)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
