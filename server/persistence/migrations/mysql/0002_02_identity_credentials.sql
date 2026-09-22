CREATE TABLE IF NOT EXISTS iam_password_credentials (
    user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    algorithm VARCHAR(96) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    format_version INT UNSIGNED NOT NULL,
    iterations INT UNSIGNED NOT NULL,
    salt VARBINARY(64) NOT NULL,
    derived_key VARBINARY(128) NOT NULL,
    pepper_ref VARCHAR(160) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (user_id),
    CONSTRAINT fk_iam_password_credentials_user FOREIGN KEY (user_id)
        REFERENCES iam_users(user_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_iam_password_credentials_format CHECK (format_version > 0),
    CONSTRAINT chk_iam_password_credentials_iterations CHECK (iterations > 0),
    CONSTRAINT chk_iam_password_credentials_salt CHECK (OCTET_LENGTH(salt) >= 16),
    CONSTRAINT chk_iam_password_credentials_key CHECK (OCTET_LENGTH(derived_key) >= 32)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
