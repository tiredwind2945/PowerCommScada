CREATE TABLE history_retention_evidence (
 evidence_id VARCHAR(64) NOT NULL, target_key VARCHAR(64) NOT NULL, sequence NUMERIC(20) NOT NULL, chunk_id VARCHAR(64) NOT NULL,
 row_version NUMERIC(20) NOT NULL, record_bytes BYTEA NOT NULL,
 PRIMARY KEY(evidence_id),
 UNIQUE(target_key,sequence),CHECK(sequence>0),CHECK(row_version>0)
)
