ALTER TABLE project_engineering_setups
    DROP CHECK chk_engineering_setup_size,
    MODIFY COLUMN setup_json LONGBLOB NOT NULL,
    ADD CONSTRAINT chk_engineering_setup_size CHECK (OCTET_LENGTH(setup_json) BETWEEN 1 AND 201326591)
