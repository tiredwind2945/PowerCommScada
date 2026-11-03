CREATE TABLE project_publication_bundle_bindings (
    publication_id VARCHAR(64) NOT NULL PRIMARY KEY,
    manifest_sha256 CHAR(64) NOT NULL,
    plan_sha256 CHAR(64) NOT NULL,
    CONSTRAINT fk_publication_bundle_task FOREIGN KEY (publication_id) REFERENCES project_publication_tasks(publication_id)
)
