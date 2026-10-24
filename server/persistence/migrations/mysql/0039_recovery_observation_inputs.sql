CREATE TABLE recovery_observation_inputs (
 stream_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
 sequence BIGINT UNSIGNED NOT NULL,record_bytes MEDIUMBLOB NOT NULL,
 record_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,payload_bytes INT UNSIGNED NOT NULL,
 PRIMARY KEY(stream_id,sequence),FOREIGN KEY(stream_id) REFERENCES recovery_observation_streams(stream_id),
 CHECK(sequence>0),CHECK(payload_bytes BETWEEN 1 AND 65536),CHECK(OCTET_LENGTH(record_bytes)=payload_bytes)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
