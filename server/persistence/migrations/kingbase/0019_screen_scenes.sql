-- KingbaseES adapter input; real database verification remains required.
CREATE TABLE project_screen_scenes (
    revision_id VARCHAR(64) NOT NULL,
    screen_id VARCHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    scene_json BYTEA NOT NULL,
    PRIMARY KEY (revision_id, screen_id),
    CONSTRAINT fk_screen_scene_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_screen_scene_row_version CHECK (row_version > 0),
    CONSTRAINT chk_screen_scene_size CHECK (OCTET_LENGTH(scene_json) BETWEEN 1 AND 2097152)
)
