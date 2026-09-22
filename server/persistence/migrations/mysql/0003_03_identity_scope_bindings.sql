CREATE TABLE IF NOT EXISTS iam_subject_role_scope_bindings (
    binding_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    subject_type VARCHAR(24) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    subject_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    role_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    scope_type VARCHAR(24) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    scope_id VARCHAR(128) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    valid_from DATETIME(6) NULL,
    valid_until DATETIME(6) NULL,
    enabled TINYINT(1) NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (binding_id),
    INDEX ix_iam_bindings_subject (subject_type, subject_id, project_id),
    INDEX ix_iam_bindings_role (role_id),
    CONSTRAINT fk_iam_bindings_role FOREIGN KEY (role_id)
        REFERENCES iam_roles(role_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_iam_bindings_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_iam_bindings_subject_type CHECK (
        subject_type IN ('human_user', 'system')
    ),
    CONSTRAINT chk_iam_bindings_scope_type CHECK (
        scope_type IN ('project', 'station', 'area', 'equipment', 'point')
    ),
    CONSTRAINT chk_iam_bindings_project_scope CHECK (
        scope_type <> 'project' OR scope_id = project_id
    ),
    CONSTRAINT chk_iam_bindings_validity CHECK (
        valid_from IS NULL OR valid_until IS NULL OR valid_until > valid_from
    ),
    CONSTRAINT chk_iam_bindings_enabled CHECK (enabled IN (0, 1)),
    CONSTRAINT chk_iam_bindings_row_version CHECK (row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
