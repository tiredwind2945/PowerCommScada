CREATE TABLE history_retention_fixed_pins (
 pin_id VARCHAR(64) NOT NULL, project_id VARCHAR(64) NOT NULL, target_key VARCHAR(64) NOT NULL, pin_state VARCHAR(16) NOT NULL,
 row_version NUMERIC(20) NOT NULL, record_bytes BYTEA NOT NULL,
 PRIMARY KEY(pin_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(pin_state IN ('active','released','archived')),
 CHECK(OCTET_LENGTH(record_bytes) BETWEEN 1 AND 33554432)
)
