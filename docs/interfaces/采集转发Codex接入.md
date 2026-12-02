# 采集转发 Codex 接入

首版适用于同一台 Linux 电脑上的 Codex 桌面端及统一安装器创建的独立采集转发实例。从采集配置的「高级配置 → Codex 接入」启用实例授权。程序包提供 `install/current/bin/powercommscada-mcp` 和 `install/current/share/powercommscada/mcp/codex.example.toml`。用实际实例路径替换示例中的路径，在 Codex 设置的「MCP servers」添加对应的 stdio 程序，或运行以下命令后重启 Codex。

```bash
codex mcp add powercommscada-forward -- \
  /absolute/forward-instance/install/current/bin/powercommscada-mcp \
  --instance /absolute/forward-instance
```

在 Codex 会话中添加点表文件，或添加只放本次点表的文件夹。可说「导入这些点表，按文件名里的 IPv4 配置设备，把每份表的前 100 个遥信点转发到已有的‘调度主站’，保存成草稿」。也可给出表与装置的对照关系。默认 IEC 104 采集端口 2404、公共地址 1、时区 UTC。文件夹只取直接包含的常规点表文件，支持 CSV、TSV、TXT、XLS 和 XLSX。

Codex 将所选附件路径作为独立的参数交给文件助手。助手在本机递交字节，多次交接可用 `stage --batch <批次ID> -- <文件路径>` 追加。单批最多 100 份，单份最多 2 MiB，原件共 40 MiB。常规草稿上限 64 MiB。方案有疑问时，通过任务明细定位文件、表头、样例、工作表和行号，再补充参数。保存完成后打开草稿链接，经网页核对并确认发布。通过 MCP 可独立查询发布回执和节点实际代次、摘要及状态。

## 接口及存储

MCP 专用的套接字服务、批次处理、选点和映射规划集中在 `server/app/src/mcp/`。独立采集转发组合入口负责注册模块，草稿读写与发布沿用现有配置服务。

- 工具、参数和本机交接见 [MCP v1 契约](../../contracts/forward/mcp/v1/README.md)。MCP 只连接实例私有 Unix 套接字，两端核对本机用户和实例。工具无运行启用、控制、重建或文件任意读取入口。网页访问仍走原账号和会话。
- `GET /api/forward-local/v1/mcp/grant` 查询接入状态。 `POST` 使用 `{schemaVersion:1,enabled:true|false}` 更新。两者要求当前本机项目同一角色绑定具有 `forward.mcp.manage` 和点表、通道及转发配置权限。写入要求原 Origin 和 CSRF 防护，授权代次递增并审计。撤销后，旧批次和未提交方案不能继续使用。
- 原草稿查询新增 `draft.source: "codexMcp"`，只对有 MCP 保存回执的草稿返回。网页仍按原草稿 ID、基础代次和摘要核对。
- 扩展表使用独立的 SQLite 版本 1，原配置库版本 2 和配置 ZIP 载荷保持兼容。草稿保存和审计回执原子提交。原任务写入结果未知时只查询原 ID。配置 ZIP 保留已发布配置、原点表和来源行，完整 SQLite 候选恢复另保留 MCP 审计并撤销恢复出的接入授权。
- 进程内暂存最多 4 批、单运行任务加 2 个等待任务、最多 4 份方案。容量紧张时清理最旧批次或已完成、需补资料的方案。暂存支持在当前服务进程内最多保留 24 小时。保存的草稿和审计回执可在重启后按原任务查询。

[Codex MCP 配置](https://learn.chatgpt.com/docs/extend/mcp?surface=desktop)
