-- kingbase migration input; real database verification remains required.
CREATE TABLE iam_project_roles (
    project_id VARCHAR(64) NOT NULL,
    role_id VARCHAR(64) NOT NULL,
    PRIMARY KEY (project_id, role_id),
    CONSTRAINT fk_iam_project_role_project FOREIGN KEY (project_id) REFERENCES projects(project_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT,
    CONSTRAINT fk_iam_project_role_role FOREIGN KEY (role_id) REFERENCES iam_roles(role_id)
        ON DELETE RESTRICT ON UPDATE RESTRICT
)
