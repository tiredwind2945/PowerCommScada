-- REVIEW CANDIDATE ONLY. Not registered as a product migration.
-- Activation additionally requires backup coverage, storage identity checks,
-- a trusted recovery barrier, and bounded retention/capacity policy.
CREATE TABLE project_engineering_generation_intents (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    revision_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    operation_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    actor_user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    session_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    request_sha256 CHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    recovery_epoch BINARY(32) NOT NULL,
    expected_setup_version BIGINT UNSIGNED NOT NULL,
    expected_revision_version BIGINT UNSIGNED NOT NULL,
    state VARCHAR(20) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    setup_version BIGINT UNSIGNED NOT NULL,
    revision_version BIGINT UNSIGNED NOT NULL,
    rejection_code VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    PRIMARY KEY (project_id, operation_id),
    KEY ix_generation_intents_revision (revision_id),
    CONSTRAINT fk_generation_intents_project FOREIGN KEY (project_id) REFERENCES projects(project_id),
    CONSTRAINT fk_generation_intents_revision FOREIGN KEY (revision_id) REFERENCES project_revisions(revision_id),
    CONSTRAINT chk_generation_intents_expected CHECK (
      expected_setup_version < 18446744073709551615 AND
      expected_revision_version > 0 AND expected_revision_version < 18446744073709551615),
    CONSTRAINT chk_generation_intents_state CHECK (
      (state = 'committed' AND setup_version = expected_setup_version + 1 AND
       revision_version = expected_revision_version + 1 AND rejection_code = '') OR
      (state = 'rejected' AND setup_version = 0 AND revision_version = 0 AND rejection_code <> '') OR
      (state IN ('registered','sealed','invalidated') AND setup_version = 0 AND
       revision_version = 0 AND rejection_code = ''))
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs;
