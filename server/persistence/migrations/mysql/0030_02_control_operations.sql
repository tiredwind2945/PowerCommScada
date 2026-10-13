CREATE TABLE IF NOT EXISTS project_control_operations (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    request_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    result_json BLOB NOT NULL,
    created_at DATETIME(3) NOT NULL DEFAULT CURRENT_TIMESTAMP(3),
    PRIMARY KEY (project_id,operation_id),
    CONSTRAINT fk_ctrl_ops_proj FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_ctrl_ops_rev FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_ctrl_ops_size CHECK (OCTET_LENGTH(result_json) BETWEEN 1 AND 131072)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
