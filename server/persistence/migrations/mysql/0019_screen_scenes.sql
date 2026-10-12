CREATE TABLE IF NOT EXISTS project_screen_scenes (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    screen_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    scene_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY (revision_id, screen_id),
    CONSTRAINT fk_screen_scene_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_screen_scene_row_version CHECK (row_version > 0),
    CONSTRAINT chk_screen_scene_size CHECK (OCTET_LENGTH(scene_json) BETWEEN 1 AND 2097152)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
