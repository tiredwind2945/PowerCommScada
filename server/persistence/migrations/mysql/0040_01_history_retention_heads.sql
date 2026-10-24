CREATE TABLE IF NOT EXISTS history_retention_heads (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    kind VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    record_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY(project_id,point_id,kind),
    CONSTRAINT ck_hist_retention_head_version CHECK(row_version>0),
    CONSTRAINT ck_hist_retention_head_key CHECK((kind='guard' AND project_id='instance-retention-guard' AND point_id='retention-guard') OR (kind IN ('history','soe') AND LENGTH(project_id)>0 AND LENGTH(point_id)>0)),
    CONSTRAINT ck_hist_retention_heads_bytes CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 393216)
) ENGINE=InnoDB
