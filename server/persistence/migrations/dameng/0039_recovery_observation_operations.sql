CREATE TABLE recovery_observation_operations (
 operation_id VARCHAR(64) PRIMARY KEY,project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,
 stream_id VARCHAR(64) NOT NULL REFERENCES recovery_observation_streams(stream_id),
 start_boundary_id VARCHAR(64) NOT NULL REFERENCES recovery_observation_boundaries(boundary_id),
 end_boundary_id VARCHAR(64) NOT NULL REFERENCES recovery_observation_boundaries(boundary_id),
 operation_json BLOB NOT NULL,operation_sha256 CHAR(64) NOT NULL
)
