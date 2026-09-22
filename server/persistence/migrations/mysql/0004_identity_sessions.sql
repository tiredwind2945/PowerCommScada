CREATE TABLE IF NOT EXISTS iam_sessions (
    session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    token_hash BINARY(32) NOT NULL,
    authz_version_at_issue BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    last_activity_at DATETIME(6) NOT NULL,
    idle_expires_at DATETIME(6) NOT NULL,
    absolute_expires_at DATETIME(6) NOT NULL,
    revoked_at DATETIME(6) NULL,
    revoke_reason VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    PRIMARY KEY (session_id),
    UNIQUE KEY uq_iam_sessions_token_hash (token_hash),
    INDEX ix_iam_sessions_user (user_id, revoked_at),
    INDEX ix_iam_sessions_expiry (idle_expires_at, absolute_expires_at),
    CONSTRAINT fk_iam_sessions_user FOREIGN KEY (user_id)
        REFERENCES iam_users(user_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_iam_sessions_versions CHECK (
        authz_version_at_issue > 0 AND row_version > 0
    ),
    CONSTRAINT chk_iam_sessions_times CHECK (
        last_activity_at >= created_at
        AND idle_expires_at > last_activity_at
        AND absolute_expires_at >= idle_expires_at
    ),
    CONSTRAINT chk_iam_sessions_revocation CHECK (
        (revoked_at IS NULL AND revoke_reason IS NULL)
        OR (revoked_at IS NOT NULL AND revoke_reason IS NOT NULL)
    )
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
