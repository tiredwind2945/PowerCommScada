ALTER TABLE project_channels
    ADD COLUMN protocol_config JSON NULL,
    ADD CONSTRAINT chk_project_channel_protocol_config CHECK (
        protocol_config IS NULL OR JSON_TYPE(protocol_config) = 'OBJECT'
    )
