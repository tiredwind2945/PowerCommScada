CREATE TABLE IF NOT EXISTS project_scope_security_points (
    project_id VARCHAR(64) NOT NULL,
    point_id VARCHAR(64) NOT NULL,
    graph_version NUMERIC(20,0) NOT NULL,
    owner_type VARCHAR(24) NOT NULL,
    owner_id VARCHAR(64) NOT NULL,
    tombstone SMALLINT NOT NULL,
    PRIMARY KEY(project_id,point_id),
    FOREIGN KEY(project_id) REFERENCES projects(project_id),
    CHECK(owner_type IN ('unassigned','station','area','equipment')),
    CHECK(tombstone IN (0,1)),
    CHECK(graph_version > 0)
)
