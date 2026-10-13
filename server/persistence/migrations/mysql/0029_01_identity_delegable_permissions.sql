CREATE TABLE IF NOT EXISTS iam_role_delegable_permissions (
    role_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    permission_key VARCHAR(128) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    created_at DATETIME(6) NOT NULL,
    PRIMARY KEY (role_id, permission_key),
    CONSTRAINT fk_iam_role_delegable_role FOREIGN KEY (role_id)
        REFERENCES iam_roles(role_id) ON DELETE CASCADE ON UPDATE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
