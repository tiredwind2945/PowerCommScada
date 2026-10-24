ALTER TABLE recovery_observation_streams
 ADD COLUMN record_schema_version SMALLINT UNSIGNED NOT NULL DEFAULT 1,
 ADD COLUMN last_fence_sequence BIGINT UNSIGNED NOT NULL DEFAULT 0,
 ADD COLUMN last_fence_monotonic_nanos BIGINT UNSIGNED NOT NULL DEFAULT 0,
 ADD COLUMN source_positions_bytes LONGBLOB NULL,
 ADD CONSTRAINT ck_observation_record_version CHECK(record_schema_version IN(1,2))
