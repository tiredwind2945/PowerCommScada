CREATE TABLE IF NOT EXISTS project_engineering_point_baselines (
 revision_id VARCHAR(64) NOT NULL REFERENCES project_revisions(revision_id),
 point_id VARCHAR(64) NOT NULL, source_sha256 CHAR(64) NOT NULL,
 row_version BIGINT NOT NULL CHECK(row_version>0),
 point_json JSONB NOT NULL, origin_json JSONB NOT NULL,
 PRIMARY KEY(revision_id,point_id), UNIQUE(revision_id,source_sha256)
)
