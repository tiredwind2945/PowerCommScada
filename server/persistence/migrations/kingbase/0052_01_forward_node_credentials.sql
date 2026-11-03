CREATE TABLE IF NOT EXISTS forward_node_credentials (
 node_id VARCHAR(64) PRIMARY KEY, machine_identity_id VARCHAR(64) NOT NULL UNIQUE,
 certificate_sha256 CHAR(64) NOT NULL UNIQUE, enabled SMALLINT NOT NULL CHECK(enabled IN (0,1)),
 managed SMALLINT NOT NULL CHECK(managed IN (0,1)), row_version BIGINT NOT NULL CHECK(row_version > 0),
 authz_version BIGINT NOT NULL CHECK(authz_version > 0), created_at TIMESTAMP(6) NOT NULL, updated_at TIMESTAMP(6) NOT NULL
)
