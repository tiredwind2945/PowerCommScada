# 集控图模版本 v1

以工程修订为版本单位，已发布修订是历史快照。集控专有接口，所有读取禁用缓存，标识与版本字符串沿用画面接口。

- GET /api/v1/screens/versions?projectId=P[&beforeRevisionNumber=N]。返回 {schemaVersion:1,projectId,projectRowVersion,activeRevisionId,versions,nextBeforeRevisionNumber}。按修订号倒序，排他游标，最多 50 条。activeRevisionId、nextBeforeRevisionNumber 不存在时用 null。每项为 {revisionId,revisionNumber,revisionRowVersion,basedOnRevisionId,status,changeNote,updatedAtUtc}。时间为 UTC ISO 字符串，基线可为 null，status 为 published 或 draft。仅列已发布版本和当前生效基线的草稿。
- GET /api/v1/screens/versions?projectId=P&revisionId=R。返回 {schemaVersion:1,projectId,projectRowVersion,activeRevisionId,version,directory,directoryRowVersion,screens}，version 结构同上。无目录时 directory 为 null，directoryRowVersion 为 "0"。screens 为完整数组，每项 {screenId,rowVersion,scene}。最多 100 张，画面共 16 MiB，目录 2 MiB。必须取得整份授权，禁止部分返回。
- 读取当前基线草稿详情时可加 checkPublication=true，同一详情响应增加 publicationCheck 对象，包含 ready 布尔值和 message 字符串。服务端按正式发布规则校验整版设备目录、全部画面、引用和权威点语义。通过时消息为空，业务校验不通过返回 false 及原因，无法完成核对时请求失败。只读，不生成工件或发布任务，实际发布仍须重新校验。
- POST /api/v1/screens/versions。须带 CSRF，输入 {schemaVersion:1,projectId,revisionId,sourceRevisionId,expectedSourceRowVersion,expectedProjectRowVersion,expectedActiveRevisionId,changeNote}。revisionId 是客户端生成的新草稿号，也是未知结果查证的唯一号。sourceRevisionId 指同一工程的已发布修订，expectedActiveRevisionId 为当前生效修订。以当前生效版本为基线，在事务内同时复制所选历史的画面和设备目录，其余配置继承当前生效版本，点位主归属仍按现行授权约束校验。不覆盖已有草稿，不更改运行配置。成功 201，响应 {schemaVersion:1,projectId,version}。未知结果按原 revisionId 查询、核对基线和内容，禁止自动重发。
- 以上均要求同一工程级角色绑定具备 screen.edit、equipment.read、equipment.edit、project.edit、project.structure.edit、point.edit、point.read。涉及模板库版本的详情与恢复还需该绑定具备 equipment.template.read。回滚草稿需再次执行全部站点校验，经既有 project.publish 授权的工程发布流程显式确认。发布只接受已核对的同一修订与行版本，统一切换工程生效指针，不直接切换单张画面，不绕过节点任务与授权。
