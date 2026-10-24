CREATE TABLE history_retention_raw_baselines (
 target_key VARCHAR(64) NOT NULL,
 row_version DECIMAL(20) NOT NULL, record_bytes BLOB NOT NULL,
 PRIMARY KEY(target_key),
 CHECK(row_version>0 AND row_version<18446744073709551615)
)
