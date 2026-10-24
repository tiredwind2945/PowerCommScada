CREATE TABLE recovery_observation_inputs (
 stream_id VARCHAR(64) NOT NULL,sequence DECIMAL(20,0) NOT NULL,record_bytes BLOB NOT NULL,
 record_sha256 VARCHAR(64) NOT NULL,payload_bytes INTEGER NOT NULL,PRIMARY KEY(stream_id,sequence),
 FOREIGN KEY(stream_id) REFERENCES recovery_observation_streams(stream_id),CHECK(sequence>0),CHECK(payload_bytes BETWEEN 1 AND 65536)
)
