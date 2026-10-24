CREATE TABLE history_retention_producer_inputs (
 input_id VARCHAR(64) NOT NULL, producer_id VARCHAR(64) NOT NULL, producer_sequence DECIMAL(20) NOT NULL, project_id VARCHAR(64) NOT NULL, point_id VARCHAR(64) NOT NULL, input_state VARCHAR(16) NOT NULL,
 row_version DECIMAL(20) NOT NULL, record_bytes BLOB NOT NULL,
 PRIMARY KEY(input_id),
 CHECK(row_version>0 AND row_version<18446744073709551615),
 CHECK(producer_sequence>0),
 CHECK(input_state IN ('pending','committed','filtered','rejected','archived'))
)
