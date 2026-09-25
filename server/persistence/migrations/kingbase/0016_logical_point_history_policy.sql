-- Future KingbaseES adapter input. Syntax and migration runner require real DB verification.
ALTER TABLE logical_points
    ADD COLUMN history_policy JSONB NULL,
    ADD CONSTRAINT chk_logical_point_history_policy CHECK (
        history_policy IS NULL OR jsonb_typeof(history_policy) = 'object'
    )
