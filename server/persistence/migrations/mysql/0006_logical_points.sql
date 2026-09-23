CREATE TABLE IF NOT EXISTS logical_points (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_type VARCHAR(32) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    point_name VARCHAR(200) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs NOT NULL,
    unit VARCHAR(32) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (revision_id, point_id),
    KEY ix_logical_points_point (point_id),
    CONSTRAINT fk_logical_points_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_logical_points_type CHECK (point_type IN
        ('single_point', 'double_point', 'analog', 'counter', 'enumeration', 'text')),
    CONSTRAINT chk_logical_points_version CHECK (row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
