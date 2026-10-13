-- kingbase migration input; real database verification remains required.
ALTER TABLE iam_administration_audit
    ADD COLUMN module_id VARCHAR(64) NOT NULL DEFAULT 'identity',
    ADD COLUMN request_id VARCHAR(128) NOT NULL DEFAULT '',
    ADD COLUMN session_id VARCHAR(64) NOT NULL DEFAULT '',
    ADD COLUMN source_id VARCHAR(128) NOT NULL DEFAULT '',
    ADD COLUMN reason_code VARCHAR(128) NOT NULL DEFAULT '',
    ADD COLUMN task_id VARCHAR(64) NOT NULL DEFAULT '',
    ADD COLUMN command_id VARCHAR(64) NOT NULL DEFAULT '',
    ADD COLUMN config_revision VARCHAR(64) NOT NULL DEFAULT '',
    ADD COLUMN authz_version DECIMAL(20,0) NOT NULL DEFAULT 0,
    ADD COLUMN payload_sha256 CHAR(64) NULL
