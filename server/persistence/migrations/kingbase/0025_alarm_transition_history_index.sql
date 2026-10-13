-- KingbaseES adapter input; real database verification remains required.
CREATE INDEX idx_alarm_transition_project_ordinal ON alarm_transitions (project_id, ordinal, config_revision, rule_id)
