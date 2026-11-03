CREATE TABLE IF NOT EXISTS forward_node_credentials (
    node_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    machine_identity_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    certificate_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    enabled TINYINT(1) NOT NULL,
    managed TINYINT(1) NOT NULL,
    row_version BIGINT UNSIGNED NOT NULL,
    authz_version BIGINT UNSIGNED NOT NULL,
    created_at DATETIME(6) NOT NULL,
    updated_at DATETIME(6) NOT NULL,
    PRIMARY KEY (node_id),
    UNIQUE KEY uq_forward_machine_identity (machine_identity_id),
    UNIQUE KEY uq_forward_certificate (certificate_sha256),
    CONSTRAINT chk_forward_node_flags CHECK (enabled IN (0,1) AND managed IN (0,1)),
    CONSTRAINT chk_forward_node_versions CHECK (row_version > 0 AND authz_version > 0)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
