-- dameng migration input; real database verification remains required.
CREATE TABLE iam_administration_audit (
    audit_sequence BIGINT IDENTITY(1,1) NOT NULL,
    audit_id VARCHAR(64) NOT NULL,
    project_id VARCHAR(64) NULL,
    actor_id VARCHAR(64) NOT NULL,
    action VARCHAR(128) NOT NULL,
    subject_type VARCHAR(24) NOT NULL,
    subject_id VARCHAR(64) NOT NULL,
    outcome VARCHAR(24) NOT NULL,
    occurred_at TIMESTAMP(6) NOT NULL,
    detail_json CLOB NOT NULL,
    PRIMARY KEY (audit_sequence),
    CONSTRAINT chk_iam_audit_detail_size CHECK (LENGTH(detail_json) <= 8192)
)
