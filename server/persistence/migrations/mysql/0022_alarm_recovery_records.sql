CREATE TABLE IF NOT EXISTS alarm_recovery_records (
    ordinal BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    record_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    sequence BIGINT UNSIGNED NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_kind VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    rule_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    rule_fingerprint VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    record_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY (record_id),
    UNIQUE KEY uq_alarm_recovery_ordinal (ordinal),
    INDEX idx_alarm_recovery_query (project_id, point_id, ordinal),
    INDEX idx_alarm_recovery_input (project_id, node_id, stream_id, sequence),
    CONSTRAINT fk_alarm_recovery_input FOREIGN KEY (project_id,node_id,stream_id,sequence)
        REFERENCES event_inputs(project_id,node_id,stream_id,sequence) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_alarm_recovery_kind CHECK (record_kind IN ('transition','gap')),
    CONSTRAINT chk_alarm_recovery_size CHECK (OCTET_LENGTH(record_json) BETWEEN 1 AND 131072)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
