CREATE TABLE IF NOT EXISTS alarm_transitions (
    ordinal BIGINT UNSIGNED NOT NULL AUTO_INCREMENT,
    transition_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    config_revision VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    rule_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    transition_json MEDIUMBLOB NOT NULL,
    PRIMARY KEY (transition_id),
    UNIQUE KEY uq_alarm_transition_ordinal (ordinal),
    INDEX idx_alarm_transition_query (project_id, config_revision, rule_id, ordinal),
    CONSTRAINT fk_alarm_transition_project FOREIGN KEY (project_id)
        REFERENCES projects(project_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_alarm_transition_rule FOREIGN KEY (config_revision, rule_id)
        REFERENCES project_alarm_rules(revision_id, rule_id) ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT chk_alarm_transition_size CHECK (OCTET_LENGTH(transition_json) BETWEEN 1 AND 131072)
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
