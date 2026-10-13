CREATE TABLE IF NOT EXISTS iam_project_users (
    project_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    user_id VARCHAR(64) CHARACTER SET ascii COLLATE ascii_bin NOT NULL,
    PRIMARY KEY (project_id, user_id),
    CONSTRAINT fk_iam_project_user_project FOREIGN KEY (project_id) REFERENCES projects(project_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_iam_project_user_user FOREIGN KEY (user_id) REFERENCES iam_users(user_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT
) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4 COLLATE=utf8mb4_0900_as_cs
