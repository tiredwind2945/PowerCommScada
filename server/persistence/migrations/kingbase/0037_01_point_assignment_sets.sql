CREATE TABLE IF NOT EXISTS project_point_assignment_sets (
    revision_id VARCHAR(64) NOT NULL,
    row_version NUMERIC(20,0) NOT NULL,
    PRIMARY KEY(revision_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
    CHECK(row_version > 0)
)
