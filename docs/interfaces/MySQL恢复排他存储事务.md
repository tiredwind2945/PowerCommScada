# MySQL 恢复排他存储事务

契约见[恢复存储事务 v1](../../contracts/package/v2/recovery-storage-transaction.md)。本轮提供SQL适配器私有原语 `package_recovery::ExclusiveTransaction`，供后续类型化安装仓储在一个拥有线程、一个有界同步调用中使用；没有工程业务层SQL接口、HTTP、恢复CLI动作或应用装配。

事务与完整快照共用 `instanceStorageTables()` 的45表闭合集合，迁移器与事务共用 `instanceMigrationLockName()`，既有迁移锁名字节及全部迁移checksum保持。连接先取得排他迁移锁，再以固定白名单SQL锁全部表，包括IAM、会话、共享审计、实时/历史/控制和恢复密文表、两张迁移记录表。没有新增业务实体、DDL或参与器；生产包仍为source35/35参与器。

取得表锁前后检查完整表集，拒绝额外表/view、非InnoDB及trigger；持锁后核对完整内置迁移ID、版本、phase和checksum。trigger盘点须具有本库或全局直接TRIGGER权限，避免元数据行被隐藏后误判“无trigger”；当前不解析角色间接授权。连接只接受MySQL8版本边界，关闭自动重连，复核同一CONNECTION_ID、autocommit和迁移锁所有权。错误仅返回固定分类码，不透出驱动SQL、凭据或路径。

MySQL在 `START TRANSACTION` 时会释放已有表锁，`UNLOCK TABLES` 也可能隐式提交，因此这里使用 `SET autocommit=0 → LOCK TABLES ... WRITE → 显式COMMIT → 关闭连接`；失败路径直接关闭连接回滚，不用UNLOCK作补偿。语义依据：[MySQL8 LOCK TABLES事务规则](https://dev.mysql.com/doc/refman/8.0/en/lock-tables.html)。安装器不能通过内部连接手工发事务、DDL/DCL、锁或autocommit命令。

| 方法/结果 | 含义 |
| --- | --- |
| acquire | 在当前授权、取消和截止检查下取得全表排他边界；有界等旧事务和迁移锁；失败关闭专用连接 |
| check | 同线程复核当前门禁、截止及原连接边界，失败立即关闭 |
| commit + FinalGate | 最终门禁使用同一持锁连接，随后再盘点和复核；不跨连接查询被锁目标库的IAM |
| Committed | 已提交并通过提交后复核，关闭连接释放锁 |
| Unknown | 已提交请求失败或提交后授权/连接/截止复核失败；可能已提交，不自动重放或声称回滚 |
| rollback / 析构 | 未提交操作通过关闭连接回滚并释放表锁、迁移锁；对象不可复用 |

默认锁等待2秒，可配1～5秒；同步调用工作预算默认30秒，可配1～30秒。复核为合作式，没有独立后台定时器释放空闲对象；同步SQL受连接超时及锁等待约束，截止不构成逐毫秒硬时限。内部操作必须在有限步骤间check并在调用结束析构，禁止跨异步回调持有连接。未经授权的空回调、异常、取消与错线程均不能提交，错线程方法不借用连接，也不关闭拥有线程的有效事务。

该原语没有读取安装来源或写业务恢复数据。数据库表锁不代替应用任务排空、控制停发、Forward交接、源与目标重新规划、当前同条grant、IAM审核、秘密处理或激活流程；不能拿 `acquire` 成功当恢复资格。常规运行实例可能因外部持锁而查询/写入失败，因此正式恢复仍须先进入明确维护流程。现有执行/安装/激活标记及恢复blocker全部保持。

后续已补[持锁授权与目标盘点](恢复持锁授权与目标盘点.md)：在该私有原语中固定同连接SQL授权器，并共享完整native捕获事务体，不通过其他连接盘点目标。原表之外登记固定查询别名以支持持锁JOIN；不是新增物理表或解除业务安装门槛。
