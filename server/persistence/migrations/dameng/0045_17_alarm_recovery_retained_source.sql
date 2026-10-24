-- Replace only the raw-row existence FK with repository/archival prefix proof.
-- Preserve every immutable recovery row; no cascade or foreign-key bypass.
ALTER TABLE alarm_recovery_records DROP CONSTRAINT fk_alarm_recovery_input
