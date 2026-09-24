-- Future KingbaseES adapter input; requires real DB verification.
ALTER TABLE project_publication_tasks DROP CONSTRAINT chk_publication_status;
ALTER TABLE project_publication_tasks ADD CONSTRAINT chk_publication_status CHECK (
    task_status IN ('pending_authorization', 'preparing', 'prepared', 'activating',
                    'node_applied_pending_commit', 'completed', 'rejected',
                    'failed', 'actual_unknown', 'expired'))
