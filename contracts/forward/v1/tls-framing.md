# Forward 内部传输 v1 草案

2026-11-03 节点身份续接：正式入口可显式选择数据库动态信任，收发和空闲连接会检查可失效的机器证明，见[节点动态信任](node-trust.md)。以下首版实施状态保留历史语境；运行/发布能力以各消息契约及最新验证记录为准。

此文档只定义 TLS 连接内的消息边界，不改变各 JSON schema。每条消息以 4 字节
网络序无符号长度开头，后接该长度的原始 UTF-8 JSON 字节。长度不得为零。
一条 TLS 连接只承载一个已认证 Forward 节点会话，连接关闭即撤销会话；
重连须重新双向认证、发送 `ForwardHello` 并取得新 `ForwardWelcome`。

- 只接受双向校验证书的 TLS 1.3 连接；不得忽略证书错误。服务端将客户端叶证书
  DER 的 SHA-256 指纹映射到可信节点登记，不能从 Hello 的
  `machineIdentityId` 自报值建立身份。
- 首帧必须是 `ForwardHello`，最大 16 KiB；认证/登记/能力检查完成前不处理
  点值、事件、配置回执或任何其他消息。首帧超时或长度无效即关闭连接。
- `ForwardWelcome` 最大 256 KiB。进入会话后 SCADA 入站回执目前只接受
  `ConfigResult`，最大 4 KiB；其他消息类型待各自数据链路实现后再启用。
- 每连接最多缓存一个 12 MiB 配置发送帧，出站队列超限即拒绝写入；接收端
  在读取完整载荷前先检查长度。未来增量/快照的限制仍以其独立 schema 为准。
- `sessionEpoch` 由 SCADA 连接管理器新分配，不能取 Hello 或证书中的值。
  目前只有进程内代次分配；跨重启防重放与持久会话记录尚未交付。

本草案不授予配置发布、控制或点值上行权限。证书信任、指纹登记与工程范围
须来自部署配置和业务仓储；连接建立后的每条业务消息仍逐次核对会话、工程和修订。

`Welcome.projects[].expectedConfigRevision` 是当前获 SCADA 认可的已生效版本，
用于点值上行校验，也作为准备请求的乐观基线；`null` 表示尚无获认可版本，
点值上行仍被禁止。`PrepareConfig.expectedActualRevision` 必须等于此基线及
Forward 本地实际版本；`PrepareConfig.configRevision` 是拟发布的目标版本，
不要求等于基线。首次发布时基线为 `null`，目标版本非空。`ActivateConfig`
必须引用同一会话中已准备的完整发布上下文。节点报告 `applied` 后，
旧 Welcome 不因回执而自动放行目标版本点值；SCADA 持久确认并重新握手后，
才可向该节点发出认可目标版本的新 Welcome。

当前 SCADA 进程的 `forwardIngress` 启动配置默认关闭。启用时须显式提供 TLS
服务端证书、私钥、CA 路径及证书 SHA-256 指纹到节点、机器身份、工程 ID 的
部署登记；每个文件最多读取 1 MiB，最多登记 16 个节点。该登记只约束会话
准入，`ForwardWelcome.projects[].expectedConfigRevision` 目前均为空，故不授权
点值上行。单节点新会话取得 Welcome 后撤销其旧会话；进程内代次单调递增。
配置发布仍须由业务仓储与授权任务提供期望修订和模型，当前进程不发送
`PrepareConfig`/`ActivateConfig`。
