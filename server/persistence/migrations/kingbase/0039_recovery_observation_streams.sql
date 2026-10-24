CREATE TABLE recovery_observation_streams (
 stream_id VARCHAR(64) NOT NULL,project_id VARCHAR(64) NOT NULL,node_id VARCHAR(64) NOT NULL,
 config_revision VARCHAR(64) NOT NULL,capture_id VARCHAR(64) NOT NULL,monotonic_epoch VARCHAR(64) NOT NULL,
 context_bytes BYTEA NOT NULL,next_sequence NUMERIC(20,0) NOT NULL,row_version NUMERIC(20,0) NOT NULL,capture_closed SMALLINT NOT NULL DEFAULT 0,
 last_store_sequence NUMERIC(20,0) NOT NULL,last_monotonic_nanos NUMERIC(20,0) NOT NULL,checkpoint_id VARCHAR(64) NOT NULL,
 consumer_retained_from NUMERIC(20,0) NOT NULL DEFAULT 0,consumer_next_sequence NUMERIC(20,0) NOT NULL DEFAULT 0,
 consumer_row_version NUMERIC(20,0) NOT NULL DEFAULT 0,consumer_installation_id VARCHAR(64) NOT NULL DEFAULT '',
 PRIMARY KEY(stream_id),UNIQUE(project_id,node_id,capture_id),CHECK(next_sequence>0),CHECK(row_version>0),CHECK(capture_closed IN(0,1)),
 CHECK(OCTET_LENGTH(context_bytes) BETWEEN 1 AND 1024)
)
