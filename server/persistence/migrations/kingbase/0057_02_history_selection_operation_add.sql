-- KingbaseES migration input; real database verification remains required.
ALTER TABLE project_engineering_operations ADD CONSTRAINT chk_engineering_operation_action CHECK (action IN ('initialize','save','generate','historySelect'))
