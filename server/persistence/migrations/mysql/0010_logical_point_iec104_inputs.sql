ALTER TABLE logical_points
    ADD COLUMN iec104_inputs JSON NULL,
    ADD CONSTRAINT chk_logical_point_iec104_inputs CHECK (
        iec104_inputs IS NULL OR JSON_TYPE(iec104_inputs) = 'ARRAY'
    )
