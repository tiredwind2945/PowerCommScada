-- Future DM adapter input. JSON column syntax and migration runner require real DB verification.
ALTER TABLE logical_points
    ADD history_policy CLOB NULL
