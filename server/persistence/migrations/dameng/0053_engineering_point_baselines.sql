CREATE TABLE project_engineering_point_baselines (
 revision_id VARCHAR(64) NOT NULL REFERENCES project_revisions(revision_id),
 point_id VARCHAR(64) NOT NULL, source_sha256 CHAR(64) NOT NULL,
 row_version BIGINT NOT NULL CHECK(row_version>0),
 point_json CLOB NOT NULL, origin_json CLOB NOT NULL,
 PRIMARY KEY(revision_id,point_id), UNIQUE(revision_id,source_sha256)
)
