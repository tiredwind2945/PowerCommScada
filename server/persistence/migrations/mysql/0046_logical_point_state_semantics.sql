ALTER TABLE logical_points
    ADD COLUMN state_semantics JSON NULL,
    ADD CONSTRAINT chk_logical_point_state_semantics CHECK (
        state_semantics IS NULL OR JSON_TYPE(state_semantics) = 'OBJECT'
    )
