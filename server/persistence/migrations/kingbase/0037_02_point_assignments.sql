CREATE TABLE IF NOT EXISTS project_point_assignments (
    revision_id VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    owner_type VARCHAR(24) NOT NULL,
    owner_id VARCHAR(64) NOT NULL,
    row_version NUMERIC(20,0) NOT NULL,
    PRIMARY KEY(revision_id,point_id),
    FOREIGN KEY(revision_id) REFERENCES project_revisions(revision_id),
    CHECK(owner_type IN ('unassigned','station','area','equipment')),
    CHECK((owner_type='unassigned' AND owner_id='') OR (owner_type<>'unassigned' AND owner_id<>'')),
    CHECK(row_version > 0)
)
