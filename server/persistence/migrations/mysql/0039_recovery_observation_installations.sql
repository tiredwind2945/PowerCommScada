CREATE TABLE recovery_observation_installations (
 installation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 installation_json MEDIUMBLOB NOT NULL,installation_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 PRIMARY KEY(installation_id),UNIQUE KEY uq_recovery_observation_install_operation(operation_id),
 FOREIGN KEY(operation_id) REFERENCES recovery_observation_operations(operation_id),
 CHECK(OCTET_LENGTH(installation_json) BETWEEN 1 AND 2097152)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
