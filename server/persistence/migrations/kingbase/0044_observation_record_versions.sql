ALTER TABLE recovery_observation_streams
 ADD COLUMN record_schema_version SMALLINT NOT NULL DEFAULT 1 CHECK(record_schema_version IN(1,2)),
 ADD COLUMN last_fence_sequence NUMERIC(20,0) NOT NULL DEFAULT 0 CHECK(last_fence_sequence>=0),
 ADD COLUMN last_fence_monotonic_nanos NUMERIC(20,0) NOT NULL DEFAULT 0 CHECK(last_fence_monotonic_nanos>=0),
 ADD COLUMN source_positions_bytes BYTEA NULL
