CREATE TABLE IF NOT EXISTS calculated_history_samples (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    execution_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    sequence BIGINT UNSIGNED NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    definition_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    calculated_seconds BIGINT NOT NULL,
    calculated_nanos INT UNSIGNED NOT NULL,
    sample_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY (project_id,point_id,execution_id,sequence),
    INDEX ix_calculated_history_point_time (project_id,point_id,calculated_seconds,calculated_nanos),
    CONSTRAINT fk_calculated_history_project FOREIGN KEY(project_id) REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT ck_calculated_history_sequence CHECK(sequence>0),
    CONSTRAINT ck_calculated_history_nanos CHECK(calculated_nanos<1000000000),
    CONSTRAINT ck_calculated_history_payload CHECK(OCTET_LENGTH(sample_bytes) BETWEEN 41 AND 65536)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
