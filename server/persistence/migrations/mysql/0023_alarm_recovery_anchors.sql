CREATE TABLE IF NOT EXISTS alarm_recovery_anchors (
    ordinal BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    anchor_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    event_stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    anchor_json BLOB NOT NULL,
    anchor_sha256 BINARY(32) NOT NULL,
    record_bytes MEDIUMBLOB NOT NULL,
    record_sha256 BINARY(32) NOT NULL,
    PRIMARY KEY (project_id,node_id,anchor_id),
    UNIQUE KEY uq_alarm_anchor_ordinal (ordinal),
    CONSTRAINT fk_alarm_anchor_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_alarm_anchor_revision FOREIGN KEY (config_revision) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_alarm_anchor_header_size CHECK (OCTET_LENGTH(anchor_json) BETWEEN 1 AND 16384),
    CONSTRAINT chk_alarm_anchor_record_size CHECK (OCTET_LENGTH(record_bytes) BETWEEN 1 AND 14680064)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
