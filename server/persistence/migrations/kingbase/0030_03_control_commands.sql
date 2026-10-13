-- KingbaseES migration input; real target database verification remains required.
CREATE TABLE control_commands (
    project_id VARCHAR(64) NOT NULL,
    command_id VARCHAR(64) NOT NULL,
    actor_id VARCHAR(64) NOT NULL,
    node_id VARCHAR(64) NOT NULL,
    target_binding_id VARCHAR(64) NOT NULL,
    idempotency_key VARCHAR(64) NOT NULL,
    request_sha256 CHAR(64) NOT NULL,
    row_version BIGINT NOT NULL,
    command_status VARCHAR(32) NOT NULL,
    deadline_at TIMESTAMP(3) NOT NULL,
    updated_at TIMESTAMP(3) NOT NULL,
    archived BOOLEAN NOT NULL DEFAULT FALSE,
    command_json BYTEA NOT NULL,
    PRIMARY KEY (project_id,command_id),
    UNIQUE (project_id,actor_id,idempotency_key),
    CONSTRAINT fk_ctrl_cmd_proj FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT chk_ctrl_cmd_ver CHECK (row_version > 0),
    CONSTRAINT chk_ctrl_cmd_size CHECK (OCTET_LENGTH(command_json) BETWEEN 1 AND 32768)
)
