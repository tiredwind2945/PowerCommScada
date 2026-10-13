CREATE TABLE IF NOT EXISTS iam_administration_audit (
    audit_sequence BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    audit_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    actor_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    action VARCHAR(128) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    subject_type VARCHAR(24) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    subject_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    outcome VARCHAR(24) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    occurred_at DATETIME(6) NOT NULL,
    detail_json JSON NOT NULL,
    PRIMARY KEY (audit_sequence),
    UNIQUE KEY uq_iam_audit_id (audit_id),
    KEY ix_iam_audit_project_time (project_id, occurred_at, audit_sequence),
    KEY ix_iam_audit_project_sequence (project_id, audit_sequence),
    CONSTRAINT chk_iam_audit_detail_size CHECK (OCTET_LENGTH(detail_json) <= 8192)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
