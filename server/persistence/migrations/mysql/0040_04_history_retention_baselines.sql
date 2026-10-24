CREATE TABLE IF NOT EXISTS history_retention_baselines (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    kind VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    record_bytes MEDIUMBLOB NOT NULL,
    PRIMARY KEY(project_id,point_id,kind),
    CONSTRAINT ck_hist_retention_base_kind CHECK(kind IN ('history','soe')),
    CONSTRAINT ck_hist_retention_base_key CHECK(LENGTH(project_id)>0 AND LENGTH(point_id)>0),
    CONSTRAINT ck_hist_retention_baselines_bytes CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 393216)
) ENGINE=InnoDB
