-- Future KingbaseES adapter input; real database verification is required.
ALTER TABLE logical_points
    ADD COLUMN state_semantics JSONB NULL,
    ADD CONSTRAINT chk_logical_point_state_semantics CHECK (
        state_semantics IS NULL OR jsonb_typeof(state_semantics) = 'object'
    )
