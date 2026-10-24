CREATE TABLE recovery_observation_installations (
 installation_id VARCHAR(64) PRIMARY KEY,operation_id VARCHAR(64) NOT NULL UNIQUE REFERENCES recovery_observation_operations(operation_id),
 project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,installation_json BYTEA NOT NULL,installation_sha256 CHAR(64) NOT NULL,
 CHECK(OCTET_LENGTH(installation_json) BETWEEN 1 AND 2097152)
)
