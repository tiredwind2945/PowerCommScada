-- KingbaseES migration input; real database verification remains required.
ALTER TABLE project_engineering_setups DROP CONSTRAINT chk_engineering_setup_size;

ALTER TABLE project_engineering_setups ADD CONSTRAINT chk_engineering_setup_size
    CHECK (OCTET_LENGTH(setup_json) BETWEEN 1 AND 201326592)
