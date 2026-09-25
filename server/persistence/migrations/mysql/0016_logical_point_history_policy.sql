ALTER TABLE logical_points
    ADD COLUMN history_policy JSON NULL,
    ADD CONSTRAINT chk_logical_point_history_policy CHECK (
        history_policy IS NULL OR JSON_TYPE(history_policy) = 'OBJECT'
    )
