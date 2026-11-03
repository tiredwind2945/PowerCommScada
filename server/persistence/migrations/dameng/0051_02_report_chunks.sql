CREATE TABLE report_chunks (
 project_id VARCHAR(64) NOT NULL, operation_id VARCHAR(64) NOT NULL, chunk_index INTEGER NOT NULL,
 row_count INTEGER NOT NULL, chunk_hash VARCHAR(64) NOT NULL, chunk_bytes BLOB NOT NULL,
 PRIMARY KEY(project_id,operation_id,chunk_index),
 FOREIGN KEY(project_id,operation_id) REFERENCES report_tasks(project_id,operation_id)
)
