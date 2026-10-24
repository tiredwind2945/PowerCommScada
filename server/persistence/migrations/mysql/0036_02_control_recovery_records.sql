CREATE TABLE IF NOT EXISTS control_recovery_records (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_kind VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    command_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT NOT NULL,
    archived BOOLEAN NOT NULL DEFAULT FALSE,
    occupied BOOLEAN NOT NULL DEFAULT FALSE,
    resource_key VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL DEFAULT '',
    record_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY(project_id,record_kind,record_id),
    CONSTRAINT fk_ctrl_recovery_project FOREIGN KEY(project_id) REFERENCES projects(project_id),
    CONSTRAINT chk_ctrl_recovery_version CHECK(row_version>0),
    CONSTRAINT chk_ctrl_recovery_kind CHECK(record_kind IN ('execution','release','occupancy'))
)
