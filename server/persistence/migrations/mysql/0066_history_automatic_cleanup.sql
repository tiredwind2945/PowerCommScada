CREATE TABLE IF NOT EXISTS history_automatic_cleanup (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    authorized_by VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    retention_days INT UNSIGNED NOT NULL,
    enabled TINYINT(1) NOT NULL,
    cursor_point_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL DEFAULT '',
    last_batch_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL DEFAULT '',
    next_eligible_at DATETIME(6) NULL,
    last_success_at DATETIME(6) NULL,
    deleted_rows BIGINT UNSIGNED NOT NULL DEFAULT 0,
    PRIMARY KEY (project_id),
    CHECK (retention_days BETWEEN 1 AND 36500),
    CHECK (enabled IN (0,1))
) ENGINE=InnoDB
