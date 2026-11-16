ALTER TABLE project_engineering_operations
    DROP CHECK chk_engineering_operation_action,
    ADD CONSTRAINT chk_engineering_operation_action CHECK (action IN ('initialize','save','generate','historySelect','forwardImport'))
