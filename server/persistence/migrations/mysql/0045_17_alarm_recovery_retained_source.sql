-- Raw prefixes are now covered by typed immutable leaf/chunk/baseline evidence.
-- The archival recovery record keeps its full original event; repositories and
-- full-backup projection verify tail bytes or committed prefix SHA evidence.
-- Keep idx_alarm_recovery_input. Never cascade-delete archival recovery facts.
ALTER TABLE alarm_recovery_records DROP FOREIGN KEY fk_alarm_recovery_input
