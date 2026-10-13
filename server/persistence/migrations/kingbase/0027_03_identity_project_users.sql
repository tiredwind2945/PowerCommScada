-- kingbase migration input; real database verification remains required.
CREATE TABLE iam_project_users (
    project_id VARCHAR(64) NOT NULL,
    user_id VARCHAR(64) NOT NULL,
    PRIMARY KEY (project_id, user_id),
    CONSTRAINT fk_iam_project_user_project FOREIGN KEY (project_id) REFERENCES projects(project_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_iam_project_user_user FOREIGN KEY (user_id) REFERENCES iam_users(user_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT
)
