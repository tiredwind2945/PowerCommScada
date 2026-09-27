CREATE TABLE IF NOT EXISTS history_event_samples (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    sequence BIGINT UNSIGNED NOT NULL, event_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, received_seconds BIGINT NOT NULL, received_nanos INT NOT NULL,
    sample_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY (project_id,node_id,stream_id,sequence),
    UNIQUE (project_id,node_id,event_id),
    FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT ck_history_event_sequence CHECK (sequence >= 1 AND sequence < 18446744073709551615),
    CONSTRAINT ck_history_event_nanos CHECK (received_nanos >= 0 AND received_nanos < 1000000000),
    INDEX ix_history_event_point_time (project_id,point_id,received_seconds,received_nanos,node_id,stream_id,sequence)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
