CREATE TABLE IF NOT EXISTS project_scope_plans (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    plan_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    publication_id VARCHAR(64) NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    plan_json MEDIUMBLOB NOT NULL,
    created_at DATETIME(6) NOT NULL,
    expires_at DATETIME(6) NOT NULL,
    PRIMARY KEY(project_id,plan_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
    CHECK(row_version > 0),
    CHECK(expires_at > created_at)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
