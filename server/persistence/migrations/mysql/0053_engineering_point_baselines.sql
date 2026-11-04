CREATE TABLE IF NOT EXISTS project_engineering_point_baselines (
 revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 source_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 row_version BIGINT UNSIGNED NOT NULL,
 point_json JSON NOT NULL,
 origin_json JSON NOT NULL,
 PRIMARY KEY(revision_id,point_id),
 UNIQUE KEY uq_engineering_baseline_source(revision_id,source_sha256),
 CONSTRAINT fk_engineering_baseline_revision FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
 CONSTRAINT chk_engineering_baseline_version CHECK(row_version>0),
 CONSTRAINT chk_engineering_baseline_size CHECK(OCTET_LENGTH(point_json)+OCTET_LENGTH(origin_json)<=16384)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
