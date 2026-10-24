CREATE TABLE history_retention_producers (
 producer_id VARCHAR(64) NOT NULL, producer_state VARCHAR(16) NOT NULL,
 row_version DECIMAL(20) NOT NULL, record_bytes BLOB NOT NULL,
 PRIMARY KEY(producer_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(producer_state IN ('running','sealed','interrupted','archived'))
)
