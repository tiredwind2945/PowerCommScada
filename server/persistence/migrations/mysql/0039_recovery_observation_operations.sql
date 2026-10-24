CREATE TABLE recovery_observation_operations (
 operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 start_boundary_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 end_boundary_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 operation_json MEDIUMBLOB NOT NULL,operation_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 PRIMARY KEY(operation_id),FOREIGN KEY(stream_id) REFERENCES recovery_observation_streams(stream_id),
 FOREIGN KEY(start_boundary_id) REFERENCES recovery_observation_boundaries(boundary_id),
 FOREIGN KEY(end_boundary_id) REFERENCES recovery_observation_boundaries(boundary_id),
 CHECK(OCTET_LENGTH(operation_json) BETWEEN 1 AND 2097152)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
