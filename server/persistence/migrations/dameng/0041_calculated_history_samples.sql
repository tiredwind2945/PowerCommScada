CREATE TABLE calculated_history_samples (
    project_id VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    execution_id VARCHAR(64) NOT NULL,
    sequence DECIMAL(20,0) NOT NULL,
    config_revision VARCHAR(64) NOT NULL,
    definition_sha256 CHAR(64) NOT NULL,
    calculated_seconds BIGINT NOT NULL,
    calculated_nanos INTEGER NOT NULL,
    sample_bytes BLOB NOT NULL,
    PRIMARY KEY(project_id,point_id,execution_id,sequence),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    CHECK(sequence BETWEEN 1 AND 18446744073709551615),
    CHECK(calculated_nanos BETWEEN 0 AND 999999999)
)
