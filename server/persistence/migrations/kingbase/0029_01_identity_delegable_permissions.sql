-- kingbase migration input; real database verification remains required.
CREATE TABLE iam_role_delegable_permissions (
    role_id VARCHAR(64) NOT NULL,
    permission_key VARCHAR(128) NOT NULL,
    created_at TIMESTAMP(6) NOT NULL,
    PRIMARY KEY (role_id, permission_key),
    CONSTRAINT fk_iam_role_delegable_role FOREIGN KEY (role_id)
        REFERENCES iam_roles(role_id) ON DELETE CASCADE
)
