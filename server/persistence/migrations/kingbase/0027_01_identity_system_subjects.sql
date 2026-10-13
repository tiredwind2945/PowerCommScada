-- kingbase migration input; real database verification remains required.
CREATE TABLE iam_system_subjects (
    system_id VARCHAR(64) NOT NULL,
    project_id VARCHAR(64) NOT NULL,
    display_name VARCHAR(256) NOT NULL,
    enabled SMALLINT NOT NULL,
    authz_version BIGINT NOT NULL,
    row_version BIGINT NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    channel_id VARCHAR(64) NOT NULL,
    peer_identity VARCHAR(512) NOT NULL,
    trust_mode VARCHAR(32) NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    updated_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY (system_id),
    CONSTRAINT fk_iam_system_project FOREIGN KEY (project_id) REFERENCES projects(project_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_iam_system_enabled CHECK (enabled IN (0, 1)),
    CONSTRAINT chk_iam_system_versions CHECK (authz_version > 0 AND row_version > 0)
)
