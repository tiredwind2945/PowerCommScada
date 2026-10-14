# 实例工程包操作授权 v1

`instance-grants.schema.json` 是部署者受保护配置的格式，不是上传包中的权限，也不是 HTTP 请求格式。配置最多 256 KiB、128 条 grant；每条 `grantId` 唯一，稳定标识不超过 64 字符，`authzVersion` 为正 uint64 十进制字符串，时间为 UTC 毫秒格式。没有凭据、文件路径、会话令牌或 `approved` 字段。

| 操作 | 必须由同一条实例 grant 同时包含的权限 |
| --- | --- |
| 完整实例备份导出 | `backup.full.export`、`iam.export`、`secret.export` |
| 完整实例备份恢复的准备与提交 | `backup.full.restore`、`iam.import`、`secret.import` |

grant 必须启用，实例、当前人类主体及 `authzVersion` 必须匹配，且当前时间处于 `[validFrom, validUntil)`。多个 grant 不合并权限；工程 `RoleBinding`、角色名称、任务 owner、旧授权回执和来源包中的账号记录都不能替代实例 grant。此版仅接受已认证的 `HumanUser` 会话；系统主体和 Forward 节点即使使用相同 ID 也不能获得该权限。首次改密受限、过期、撤销、停用或授权版本变化均拒绝敏感操作。

Create / Validate / Capture / Commit / Query / Download 每次调用重新读取 provider。复制、摘要、完整认证、逐条 typed 校验、持久状态保存及返回结果等长任务边界须重复检查；取消信号在 provider 前后及返回成功前检查。授权回执仅记录当次证据，不能复用为许可。部署配置读取或会话校验失败、未知版本、重复 grant 或不合法 grant 都失败关闭。

`DeploymentInstanceGrantProvider::protectedFileReader` 的路径只由可信部署组合根固定，读取 API 无路径参数。UNIX 实现逐目录 `openat(O_NOFOLLOW)`，拒绝可被其他用户改写的祖先目录；允许 root 所有的 sticky 临时目录作为祖先，但直接父目录必须服务用户所有且无 group/other 权限。配置文件必须同用户所有、单硬链接、普通文件、无 group/other/执行权限，读取前后核验打开句柄的元数据，超过大小上限在分配载荷前拒绝。所有阶段重新打开文件，原子替换撤权会在下一次检查生效。其他平台默认拒绝，须提供经过验证的 ACL 适配器。

`humanSessionReader` 在拥有仓储的工作线程使用 `IIdentityRepository` / `ISessionRepository` 和既有 `SessionTokenService` 查证当前人类账户与真实会话，不续期，不返回令牌、密码或 SQL 对象。配置读取前后各查证一次主体，避免配置加载期间的改密限制或撤权被忽略。通用回调只供可信组合根注入，客户端不能提交它或指定读取来源。

当前实现边界：授权领域服务、部署文件 provider、真实会话仓储桥接及导入准备服务的显式依赖注入。不修改现有工程 IAM scope，没有全局 IAM CRUD 或自动管理员初始化，也没有 AppConfig 开关、HTTP 路由、上传/下载接口或恢复 SQL 提交。未注入 provider 默认拒绝；测试通过不代表这些未装配入口已经上线。
