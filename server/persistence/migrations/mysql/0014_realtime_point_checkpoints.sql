CREATE TABLE IF NOT EXISTS realtime_point_checkpoints (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    checkpoint_id CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    next_sequence BIGINT UNSIGNED NOT NULL,
    snapshot_bytes LONGBLOB NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (project_id, node_id),
    CONSTRAINT fk_realtime_checkpoint_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
