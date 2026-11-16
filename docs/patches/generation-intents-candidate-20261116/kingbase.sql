-- REVIEW CANDIDATE ONLY. Not registered as a product migration.
-- KingbaseES requires real database and driver validation before activation.
CREATE TABLE project_engineering_generation_intents (
    project_id VARCHAR(64) NOT NULL,
    revision_id VARCHAR(64) NOT NULL,
    operation_id VARCHAR(64) NOT NULL,
    actor_user_id VARCHAR(64) NOT NULL,
    session_id VARCHAR(64) NOT NULL,
    request_sha256 CHAR(64) NOT NULL,
    recovery_epoch BYTEA NOT NULL,
    expected_setup_version NUMERIC(20,0) NOT NULL,
    expected_revision_version NUMERIC(20,0) NOT NULL,
    state VARCHAR(20) NOT NULL,
    setup_version NUMERIC(20,0) NOT NULL,
    revision_version NUMERIC(20,0) NOT NULL,
    rejection_code VARCHAR(64) NOT NULL,
    PRIMARY KEY (project_id, operation_id),
    CONSTRAINT fk_generation_intents_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_generation_intents_revision FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_generation_intents_epoch CHECK (octet_length(recovery_epoch) = 32),
    CONSTRAINT chk_generation_intents_expected CHECK (
      expected_setup_version >= 0 AND expected_setup_version < 18446744073709551615 AND
      expected_revision_version > 0 AND expected_revision_version < 18446744073709551615),
    CONSTRAINT chk_generation_intents_state CHECK (
      (state = 'committed' AND setup_version = expected_setup_version + 1 AND
       revision_version = expected_revision_version + 1 AND rejection_code = '') OR
      (state = 'rejected' AND setup_version = 0 AND revision_version = 0 AND rejection_code <> '') OR
      (state IN ('registered','sealed','invalidated') AND setup_version = 0 AND
       revision_version = 0 AND rejection_code = ''))
);
CREATE INDEX ix_generation_intents_revision ON project_engineering_generation_intents(revision_id);
