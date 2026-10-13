-- dameng migration input; real database verification remains required.
ALTER TABLE iam_administration_audit ADD (
    module_id VARCHAR(64) NOT NULL DEFAULT 'identity',
    request_id VARCHAR(128) DEFAULT '',
    session_id VARCHAR(64) DEFAULT '',
    source_id VARCHAR(128) DEFAULT '',
    reason_code VARCHAR(128) DEFAULT '',
    task_id VARCHAR(64) DEFAULT '',
    command_id VARCHAR(64) DEFAULT '',
    config_revision VARCHAR(64) DEFAULT '',
    authz_version DECIMAL(20,0) NOT NULL DEFAULT 0,
    payload_sha256 CHAR(64) NULL)
