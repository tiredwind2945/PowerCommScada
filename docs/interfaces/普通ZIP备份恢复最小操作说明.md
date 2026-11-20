# 普通 ZIP 备份与恢复核查：最小操作说明

2026-11-20 按用户要求冻结范围，不继续补做完整恢复。三业务共用同一工具；现有业务运行路径不变。**可做维护备份和待启用恢复核查，不提供恢复副本的业务启用。**

## 使用前提

- 仅 Linux `user` 模式、已包含维护排空能力的安装、MySQL 专用库；备份覆盖当前主机及其专用库，不覆盖远端节点本地状态。
- 恢复要求相同产品版本及工具已登记的同迁移版本。目标只能是同业务或正式初始化的空白未选业务部署。
- 操作者须拥有部署和私有维护目录，数据库账号具备对应读取/锁表权限；恢复另需目标建库/授权账号。目录权限是当前本机授权边界，不是 Web 授权。
- 维护目录与业务配置、数据和代次目录分离，使用绝对路径。预检检查部分磁盘空间，但尚未提前完整探测 MySQL 数据卷容量及建库/授权能力。
- 备份会短暂停止采集、输出及平台服务，固定副本后恢复原服务。按维护窗口执行，不承诺固定停顿时间。
- ZIP 不加密、不设备份密码，含账号 pepper 和 TLS 等敏感凭据，只在受控私有目录保存和传输。

以下路径、ID、版本和摘要均为占位值，不要直接复制到现有实例执行。`PRODUCT` 指安装树中的 `share/powercomm/product`；不要混用其他版本的脚本或原生工具。

## 1. 维护备份

```sh
python3 "$PRODUCT/instance_maintenance.py" backup \
  --deployment /installation/deployment.json --directory /private/backup-work \
  --request-id backup-01 --identity-domain ORIGINAL_IDENTITY_DOMAIN

python3 "$PRODUCT/instance_maintenance.py" query \
  --directory /private/backup-work --request-id backup-01
```

只有原任务 `phase=completed`、结果 `coverage=host_instance` 才表示本次主机备份完成；文件名见任务 `result.file`。单独 `export-database` 只有数据库快照，不替代主机备份。进程就绪不证明实际采集/转发正常，备份后沿原运行页面核对业务状态。

## 2. 恢复到待启用核查状态（会停止目标原业务）

目标数据库口令通过受保护环境提供，不写在命令行、日志或文档中。来源配置和连接地址不会覆盖目标部署设置。

```sh
python3 "$PRODUCT/instance_restore.py" preflight \
  --deployment /installation/deployment.json --directory /private/restore-work \
  --request-id restore-01 --file /private/incoming.zip

python3 "$PRODUCT/instance_restore.py" restore \
  --deployment /installation/deployment.json --directory /private/restore-work \
  --request-id restore-01 --expected-version TASK_VERSION \
  --preflight-sha256 PREFLIGHT_SHA256 --identity-domain TARGET_IDENTITY_DOMAIN \
  --provisioner-username TARGET_PROVISIONER \
  --provisioner-password-env TARGET_PROVISIONER_PASSWORD_ENV

python3 "$PRODUCT/instance_restore.py" query \
  --deployment /installation/deployment.json --directory /private/restore-work \
  --request-id restore-01
```

`TASK_VERSION` 与 `PREFLIGHT_SHA256` 必须取自该任务成功预检回执。恢复在独立库和新目录安装、读回后切换，只启动待启用身份服务；可使用原账号通过认证 HTTP 核查，新会话与原登录会话隔离。**目前没有配套恢复网页。**

预期结果为 `pending_activation`、`dataRestored=true`、`activationEligible=false`、`localBusinessReady=false`、`nodesState=not_verified`。这不是业务恢复成功：Forward、采集、输出、控制、发布及告警/计算等消费者保持停止。`start-review` 也只启动身份核查服务。

## 3. 失败、响应丢失与回退

先查原 requestId 和持久回执，不换 ID 重做，不把 failed/interrupted 当作成功或可重试。

| 场景 | 处理 |
| --- | --- |
| 备份失败/中断，原进程已全部停止 | 查询原备份；必要时用 `instance_maintenance.py reconcile` 核查，再以原任务当前版本显式 `resume-original`。部分进程仍运行时先检查现场。 |
| 恢复未切换且失败/中断 | 查询原恢复任务和存储状态；核对后以 `instance_restore.py resume-original` 恢复原服务，不启动候选业务。 |
| 已切换，但响应或待启用监听丢失 | 原任务 `query`，必要时 `reconcile`；确认完整描述符后可用 `start-review`，不重复安装。 |
| 待启用核查后决定放弃恢复副本 | `rollback` 排空身份服务，整体切回旧代并启动原服务；新旧库和目录保留。 |
| 描述符不完整、版本/配置变化、启动结果未知 | 保持停止并核对现场，不改 JSON、不删锁、不删代次目录强制启动。 |

恢复工具的 `resume-original`、`start-review`、`rollback` 使用 `query` 中的 **storageVersion**，不是任务版本；初始化前失败仅在查询确认未建立代次时使用 0。备份工具的 `resume-original` 使用 **任务 version**。

```sh
python3 "$PRODUCT/instance_restore.py" rollback \
  --deployment /installation/deployment.json --directory /private/restore-work \
  --request-id restore-01 --expected-version STORAGE_VERSION
```

回退后核查原业务页面及实际链路。已有代次/回退副本时当前工具会拒绝新一轮恢复；候选及旧代清理暂不提供，不要手工删除来绕过门禁。

## 暂缓项

单独业务启用、历史执行任务终结/隔离转换、队列类型化安装及消费水位对账、远端节点身份/版本核验、防源目标同时执行、维护 HTTP/共享页面、systemd 跨账号、完整独立 SQLite 和外部审计归档均不补做。不通过取消保护让恢复数据强行上线。

既有三业务小夹具验证不代表全模块非空、物理异机或大容量恢复通过；五万点待启用恢复曾中断，未计通过。本轮不补容量、长稳和全模块验收，也不更新现有部署。

详细参数和语义见[接口基础](普通ZIP实例备份基础.md)，历史证据见[待启用恢复记录](../verification/普通ZIP待启用恢复与存储代次切换-2026-11-20.md)。
