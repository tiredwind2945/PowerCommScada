-- DM BLOB already holds this range; the application enforces the 192 MiB bound.
-- Real database verification remains required.
ALTER TABLE project_engineering_setups MODIFY setup_json BLOB NOT NULL
