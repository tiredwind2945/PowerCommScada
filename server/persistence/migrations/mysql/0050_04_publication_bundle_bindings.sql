CREATE TABLE IF NOT EXISTS project_publication_bundle_bindings (
    publication_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    manifest_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    plan_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    PRIMARY KEY (publication_id),
    CONSTRAINT fk_publication_bundle_task FOREIGN KEY (publication_id) REFERENCES project_publication_tasks(publication_id)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
