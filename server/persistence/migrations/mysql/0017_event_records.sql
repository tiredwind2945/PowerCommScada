CREATE TABLE IF NOT EXISTS event_inputs (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    sequence BIGINT UNSIGNED NOT NULL, event_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, event_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY (project_id,node_id,stream_id,sequence),
    UNIQUE (project_id,node_id,event_id),
    FOREIGN KEY (project_id,node_id,stream_id) REFERENCES event_input_streams(project_id,node_id,stream_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
