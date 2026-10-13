-- KingbaseES migration input; real database verification remains required.
CREATE TABLE project_equipment_directories (
    revision_id VARCHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    directory_json BYTEA NOT NULL,
    PRIMARY KEY (revision_id),
    CONSTRAINT fk_equipment_directory_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_equipment_directory_version CHECK (row_version > 0),
    CONSTRAINT chk_equipment_directory_size CHECK (OCTET_LENGTH(directory_json) BETWEEN 1 AND 2097152)
)
