CREATE TABLE IF NOT EXISTS event_consumer_checkpoints (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    consumer_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, next_sequence BIGINT UNSIGNED NOT NULL, row_version BIGINT UNSIGNED NOT NULL,
    state_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY (project_id,node_id,stream_id,consumer_id),
    FOREIGN KEY (project_id,node_id,stream_id) REFERENCES event_input_streams(project_id,node_id,stream_id),
    CONSTRAINT ck_event_consumer_sequence CHECK (next_sequence >= 1 AND next_sequence <= 18446744073709551615),
    CONSTRAINT ck_event_consumer_version CHECK (row_version >= 1 AND row_version <= 18446744073709551615)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
