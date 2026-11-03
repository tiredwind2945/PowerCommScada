CREATE TABLE IF NOT EXISTS forward_node_project_grants (
 node_id VARCHAR(64) NOT NULL REFERENCES forward_node_credentials(node_id),
 project_id VARCHAR(64) NOT NULL REFERENCES projects(project_id),
 enabled SMALLINT NOT NULL CHECK(enabled IN (0,1)), row_version BIGINT NOT NULL CHECK(row_version > 0),
 created_at TIMESTAMP(6) NOT NULL, updated_at TIMESTAMP(6) NOT NULL, PRIMARY KEY(node_id,project_id)
)
