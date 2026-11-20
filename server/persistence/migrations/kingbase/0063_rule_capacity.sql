-- KingbaseES PostgreSQL-compatible migration input; target validation required.
ALTER TABLE project_calculation_configs DROP CONSTRAINT chk_calc_config_size, ADD CONSTRAINT chk_calc_config_size CHECK (OCTET_LENGTH(configuration_json) BETWEEN 1 AND 16777216);
-- Earlier inputs left these CHECK names to the database. Discover the exact
-- single-column byte-length CHECK instead of assuming a generated name.
DO $$
DECLARE
    item RECORD;
    old_name TEXT;
    matches INTEGER;
BEGIN
    FOR item IN SELECT * FROM (VALUES
        ('alarm_recovery_anchors', 'record_bytes', 1, 14680064, 67108864),
        ('alarm_recovery_anchor_points', 'rules_json', 2, 2097152, 16777216),
        ('recovery_observation_operations', 'operation_json', 1, 2097152, 134217728),
        ('recovery_observation_installations', 'installation_json', 1, 2097152, 134217728),
        ('observation_mono_heads', 'checkpoint_bytes', 1, 16777216, 67108864),
        ('observation_mono_boundaries', 'checkpoint_bytes', 1, 16777216, 67108864)
    ) AS limits(table_name, column_name, minimum_bytes, old_bytes, maximum_bytes)
    LOOP
        SELECT COUNT(*), MIN(c.conname::text) INTO matches, old_name
        FROM pg_constraint c JOIN pg_attribute a
            ON a.attrelid=c.conrelid AND c.conkey=ARRAY[a.attnum]
        WHERE c.conrelid=to_regclass(item.table_name) AND c.contype='c'
            AND a.attname=item.column_name
            AND lower(pg_get_constraintdef(c.oid)) LIKE '%octet_length%'
            AND pg_get_constraintdef(c.oid) LIKE '%' || item.old_bytes::text || '%';
        IF matches <> 1 THEN
            RAISE EXCEPTION 'Expected exactly one old byte CHECK for %.%', item.table_name, item.column_name;
        END IF;
        EXECUTE format('ALTER TABLE %I DROP CONSTRAINT %I, ADD CONSTRAINT %I CHECK (OCTET_LENGTH(%I) BETWEEN %s AND %s)',
            item.table_name, old_name, old_name, item.column_name, item.minimum_bytes, item.maximum_bytes);
    END LOOP;
END;
$$;
