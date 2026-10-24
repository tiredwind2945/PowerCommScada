CREATE TABLE history_retention_commands (
 operation_id VARCHAR(64) NOT NULL, project_id VARCHAR(64) NOT NULL, action VARCHAR(16) NOT NULL,
 row_version NUMERIC(20) NOT NULL, record_bytes BYTEA NOT NULL,
 PRIMARY KEY(operation_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(action IN ('configure','start','resume','cancel')),
 CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 33554432)
)
