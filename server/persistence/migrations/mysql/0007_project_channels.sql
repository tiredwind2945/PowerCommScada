CREATE TABLE IF NOT EXISTS project_channels (
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    channel_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    channel_role VARCHAR(16) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    protocol_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    enabled TINYINT UNSIGNED NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (revision_id, channel_id),
    KEY ix_project_channels_node (node_id),
    CONSTRAINT fk_project_channels_revision FOREIGN KEY (revision_id)
        REFERENCES project_revisions(revision_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_project_channels_role CHECK (channel_role IN
        ('acquisition', 'forward', 'bidirectional')),
    CONSTRAINT chk_project_channels_enabled CHECK (enabled IN (0, 1)),
    CONSTRAINT chk_project_channels_version CHECK (row_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
