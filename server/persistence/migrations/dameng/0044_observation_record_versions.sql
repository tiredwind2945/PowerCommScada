ALTER TABLE recovery_observation_streams ADD (
 record_schema_version SMALLINT DEFAULT 1 NOT NULL CHECK(record_schema_version IN(1,2)),
 last_fence_sequence NUMBER(20,0) DEFAULT 0 NOT NULL CHECK(last_fence_sequence>=0),
 last_fence_monotonic_nanos NUMBER(20,0) DEFAULT 0 NOT NULL CHECK(last_fence_monotonic_nanos>=0),
 source_positions_bytes BLOB NULL
)
