START TRANSACTION;
INSERT INTO projects(project_id,name,project_status,active_revision_id,row_version,created_at,updated_at)
VALUES('template-reuse-target','模板跨工程复用隔离验收','pending_activation',NULL,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6));
INSERT INTO iam_project_users(project_id,user_id) VALUES('template-reuse-target','builtin-admin');
INSERT INTO iam_project_roles(project_id,role_id) VALUES('template-reuse-target','builtin-administrator');
INSERT INTO iam_subject_role_scope_bindings(binding_id,subject_type,subject_id,role_id,project_id,scope_type,scope_id,scope_match_policy,enabled,row_version,created_at,updated_at)
VALUES('template-reuse-admin','human_user','builtin-admin','builtin-administrator','template-reuse-target','project','template-reuse-target','exact_v1',1,1,UTC_TIMESTAMP(6),UTC_TIMESTAMP(6));
UPDATE iam_users SET authz_version=authz_version+1,row_version=row_version+1,updated_at=UTC_TIMESTAMP(6) WHERE user_id='builtin-admin';
COMMIT;
SELECT JSON_OBJECT('targetProjectId',p.project_id,'targetStatus',p.project_status,'targetActiveRevision',p.active_revision_id,'bindingPolicy',b.scope_match_policy,'userId',u.user_id,'authzVersion',CAST(u.authz_version AS CHAR),'targetRevisions',(SELECT COUNT(*) FROM project_revisions WHERE project_id=p.project_id),'targetDirectories',(SELECT COUNT(*) FROM project_equipment_directories d JOIN project_revisions r ON r.revision_id=d.revision_id WHERE r.project_id=p.project_id)) FROM projects p JOIN iam_subject_role_scope_bindings b ON b.project_id=p.project_id JOIN iam_users u ON u.user_id=b.subject_id WHERE p.project_id='template-reuse-target' AND b.binding_id='template-reuse-admin';
