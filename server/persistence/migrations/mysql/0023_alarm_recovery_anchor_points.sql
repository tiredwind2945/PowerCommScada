CREATE TABLE IF NOT EXISTS alarm_recovery_anchor_points (
    anchor_ordinal BIGINT UNSIGNED NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_bytes BLOB NOT NULL,
    rules_json MEDIUMBLOB NOT NULL,
    evidence_sha256 BINARY(32) NOT NULL,
    PRIMARY KEY (anchor_ordinal,point_id),
    INDEX idx_alarm_anchor_point_query (project_id,point_id,anchor_ordinal),
    CONSTRAINT fk_alarm_anchor_point_parent FOREIGN KEY (anchor_ordinal) REFERENCES alarm_recovery_anchors(ordinal),
    CONSTRAINT chk_alarm_anchor_point_size CHECK (OCTET_LENGTH(point_bytes) BETWEEN 1 AND 32768),
    CONSTRAINT chk_alarm_anchor_rules_size CHECK (OCTET_LENGTH(rules_json) BETWEEN 2 AND 2097152)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
