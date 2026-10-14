# 认证源目录与跨实体引用预检

源目录只在完整密文 GCM、EOF、清单、参与器配额与摘要验证通过后，逐记录严格 typed 校验并提取。纯 metadata Projector 也供目标原生数据库的一致性快照使用；调用 Projector、构造/封装目录或计算其 SHA 不证明包已认证。源入口必须绑定 server-owned artifact SHA，目标不能用包提供的部署绑定或数据库路径。

目录仅保存类型化复合实体键、规范内容摘要、真实行版本、身份自然键摘要、引用边、计数、原记录摘要、水位和外部 pepper/节点依赖。不保留名称、显示资料、密码摘要/盐/机密值、图片、运行模型、命令参数或记录 JSON。配置/身份/派生工件/有限运行边界可进入索引；历史样本、事件、审计、控制/发布/操作/任务归档按参与器及流计数和摘要，不逐历史记录建立索引或恢复活动对象。

实体键为 kind/projectId/revisionId/localId/containerId；组合局部 owner 用规范 JSON 数组的 SHA，而不拼接裸分隔字符串。revision 的 localId 是全局修订 ID，另有按工程的 revision_number 唯一别名。账号、系统主体、角色和角色绑定保持各自全局类型命名空间；normalizedUsername 只留 SHA，自然键冲突不按显示名称匹配。画面资源、模板和图元是 scene 局部配置，由已校验 scene 的摘要覆盖。

内容 SHA 算法为 SHA-256(CompactJSON({kind, record:原记录或已严格验证的子实体对象}))。JSON 对象键由 Qt 规范输出排序，数组保留源顺序；不使用 BackupRestore 解码后的重置状态替代原记录。原参与器 SHA 继续按原 payload+LF 累计，两个算法不混用。旧 schema 的不同字段或数组顺序会保守产生内容冲突；目录不宣称语义相等就能恢复。

Required 引用必须存在且工程/修订/绑定/节点归属一致；activeRevision 必须是同工程的 published 修订。停用配置和历史 provenance 的悬空引用保留为待审核门槛，不创造虚构实体。event.inputs、history.samples、history.eventSamples 的旧修订/点/绑定/通道属于历史 provenance；引用仍存在时核对 published 修订和同节点绑定归属，缺失时保留待审核。有限实时检查点、告警运行状态和恢复锚点仍保持 Required 边界；同一规则的多个期望 fingerprint 必须一致。恢复检查点的 ordinal 与 anchorId 目标存在已检查，但二者关联到同一 anchor header 的完整 join 尚未证明，继续保留内容关联待审核门槛。节点和 peer identity 作为 ExternalTrust 依赖，包不恢复其当前信任。实际 password.pepperRef 必须在认证清单 externalSecretRefs 声明，目标仅汇集真实引用，不证明秘密可用。

默认上限为 100000 个索引实体、200000 个不同引用、10000 个流/节点及 64 MiB 保守 metadata 预算；越限拒绝，不截断。历史序号按受界的流跟踪，不以时间代替 sequence；event input 必须连续从 1 到 nextSequence-1，consumer 水位不能超出已接收边界。event inputs 的流 recordCount 计事件，参与器 recordCount 计帧。大规模历史次级唯一 ID 去重与原输入/样本逐行内容 merge 未在内存中证明，必须明确报告待审核项，不能用已认证摘要冒充这些证明。

目录与恢复计划都是可复核的非执行资料。未解决身份冲突、目标 SQL collation、SecretRef、现场 trust、跨模块草稿语义及历史去重门槛时，不授予 SQL 恢复、激活、发布或设备动作资格。
