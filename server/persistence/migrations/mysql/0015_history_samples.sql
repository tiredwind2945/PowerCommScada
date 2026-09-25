CREATE TABLE IF NOT EXISTS history_samples (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    instance_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    session_epoch BIGINT UNSIGNED NOT NULL,
    sequence BIGINT UNSIGNED NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    received_seconds BIGINT NOT NULL,
    received_nanos INT UNSIGNED NOT NULL,
    sample_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY (project_id, node_id, instance_id, stream_id, session_epoch, sequence),
    INDEX ix_history_samples_point_time
        (project_id, point_id, received_seconds, received_nanos),
    CONSTRAINT fk_history_samples_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT ck_history_samples_received_nanos CHECK (received_nanos < 1000000000)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
