CREATE TABLE IF NOT EXISTS project_point_assignment_sets (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    PRIMARY KEY(revision_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
    CHECK(row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
