CREATE TABLE IF NOT EXISTS report_chunks (
 project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL, chunk_index INTEGER NOT NULL,
 row_count INTEGER NOT NULL, chunk_hash VARCHAR(64) NOT NULL, chunk_bytes MEDIUMBLOB NOT NULL,
 PRIMARY KEY(project_id,operation_id,chunk_index),
 FOREIGN KEY(project_id,operation_id) REFERENCES report_tasks(project_id,operation_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
