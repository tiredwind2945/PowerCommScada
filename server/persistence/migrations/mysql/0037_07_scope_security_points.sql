CREATE TABLE IF NOT EXISTS project_scope_security_points (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    graph_version BIGINT UNSIGNED NOT NULL,
    owner_type VARCHAR(24) NOT NULL,
    owner_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    tombstone TINYINT NOT NULL,
    PRIMARY KEY(project_id,point_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    CHECK(owner_type IN ('unassigned','station','area','equipment')),
    CHECK(tombstone IN (0,1)),
    CHECK(graph_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
