CREATE TABLE IF NOT EXISTS iam_users (
    user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    username VARCHAR(128) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs NOT NULL,
    username_normalized VARCHAR(128) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_bin NOT NULL,
    display_name VARCHAR(256) CHARACTER SET utf8mb4 COLLATE utf8mb4_0900_as_cs NOT NULL,
    enabled TINYINT(1) NOT NULL,
    password_change_required TINYINT(1) NOT NULL,
    authz_version BIGINT UNSIGNED NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (user_id),
    UNIQUE KEY uq_iam_users_username_normalized (username_normalized),
    INDEX ix_iam_users_enabled (enabled),
    CONSTRAINT chk_iam_users_enabled CHECK (enabled IN (0, 1)),
    CONSTRAINT chk_iam_users_password_change CHECK (password_change_required IN (0, 1)),
    CONSTRAINT chk_iam_users_authz_version CHECK (authz_version > 0),
    CONSTRAINT chk_iam_users_row_version CHECK (row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
