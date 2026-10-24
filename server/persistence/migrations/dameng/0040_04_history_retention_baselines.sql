CREATE TABLE history_retention_baselines (
    project_id VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    kind VARCHAR(16) NOT NULL,
    record_bytes BLOB NOT NULL,
    PRIMARY KEY(project_id,point_id,kind),
    CONSTRAINT ck_hist_retention_base_kind CHECK(kind IN ('history','soe')),
    CONSTRAINT ck_hist_retention_base_key CHECK(LENGTH(project_id)>0 AND LENGTH(point_id)>0)
)
