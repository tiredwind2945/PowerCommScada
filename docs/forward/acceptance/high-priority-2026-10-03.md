# 高优先级收尾验收（2026-10-03）

> 历史记录：本文件从旧 Forward 仓库迁入，以下日期、源码提交、包摘要、命令和测试结果保留原执行语境，不构成 2026-10-11 单仓迁移后的重新验收。原 `tests/`、`packaging/`、`web/` 已分别迁至本仓 `tests/forward/`、`packaging/forward/`、`web/forward/`；当前构建入口见 [Forward 模块说明](../README.md)。

本记录对应 MMS SOE/带时标104、旧配置补发维护、自动留存与磁盘预警、MMS纳管闭环及发布候选工具。使用本机 Qt 6.10、独立测试数据目录和回环协议夹具；不连接厂商IED或现场设备。历史记录中的13/16套数量保留当时语境，本轮登记19套。

## 实现与边界

- MMS原始报告的 value/q/t 变化写入独立SOE库，保留标准品质、UtcTime分数、源/接收时标和来源修订；派生输出不重复入库。TI30/36使用源UTC与Server时区，缺源时标拒绝，时钟失败/未同步标记CP56 IV。嵌套DA/BDA继承变化触发已修复。
- 普通outbox schema2支持分页原文导出、大整数游标、精确内容水位、旧scope整体丢弃和损坏队首隔离；活动scope/在途记录保护、处置与专用审计同事务。隔离保留原文并计入容量；不自动重绑旧记录。只允许封装/摘要本身损坏的队首隔离，引用配置不匹配仍须恢复正确配置或明确处置旧scope。
- 历史修订恢复只创建新草稿，随后独立校验、停启应用；完全相同的scope才重放。存储维护保护当前归属仍有队列的配置来源，原正文SHA错误的最新副本不能挤掉旧的完整副本；队列或SQL读取失败则拒绝清理。
- 存储schema3迁移保留旧数据，自动维护默认关闭，单调时钟等待完整间隔、忙时延后、每轮共享有界删除额度；SOE/outbox不参与历史清理。磁盘预警为阈值转换日志与事件，64MiB写保护继续存在，不把文件大小变化当清理成功证据。
- 纳管v1保留旧Welcome信封，通过能力协商增加MMS数据/SCL原件。高级工件入口检查鉴权、CSRF、双CAS、节点/草稿/通道/点身份、模型和资源。Activate开始暂停旧SOE会话；迟到ACK不删队列，新认证会话按实际修订重发。MySQL提交原始输入后确认 `locallyPersisted`，不宣称下游业务 `targetCommitted`。

## 已执行验证

| 范围 | 实际结果 |
| --- | --- |
| Forwarder最终linux-ci构建及全量CTest | 19/19通过，0失败/跳过，113.31秒 |
| Web锁文件安装/build | 通过；最后共享点表文案后已再次离线npm ci/build并通过管理95项、Sites4项 |
| Web管理与Sites回归 | 管理95项、Sites4项通过 |
| 普通队列QtTest | 17通过，包含真实SQL迭代失败、完整结构损坏与256字符原因边界 |
| 存储QtTest | 23通过，包含迁移、调度、保护、共享额度和审计失败回滚 |
| 真实队列/存储HTTP schema | 队列6场景91响应28组合；存储9场景62响应11组合，共153响应34个不同组合通过 |
| MMS SOE与带时标104实际TCP | 7通过，TI30/36逐字节ASDU、时区/IV、q/t变化、队列重开 |
| MMS纳管与替换暂停专项 | 5通过，旧/新Welcome、真实MMS点源、旧会话暂停及新会话SOE重发 |
| Framework App | 3/3通过，76.46秒，含真实安装consumer |
| Core两MMS后端 | LIB登记29项、LEGACY登记30项均执行通过；嵌套BDA后定向7/7通过，124.69秒。4个未配置现场HOST/SCD/XLSX/XLS检查是QtTest函数内部skip，不另加CTest项，也不计现场验收 |
| SCADA完整CTest | 59执行通过，3显式跳过，0失败，33.54秒；未配置独立DB的可选用例不计实库结果 |
| 独立SCADA Web | build及34项测试通过，最后文案修复后再次通过 |
| 纯交付/候选/Docker工具 | 最终60/60通过，4.551秒；真实SIGTERM子进程覆盖probe/test阶段回收与失败报告、MMS实际stdout完成证据及9项临时Git冻结回归 |
| 真实MySQL8.0.46→双向TLS→MMS→SOE→双方重启 | 最终PASS；53次HTTP记录，40项成功响应及旧/新Welcome/请求约束通过契约检查；首次7条唯一原始SOE，双方重启后积压补发排空 |

纳管实库测试还覆盖SCL坏hash拒绝、错误通道/CSRF/CAS拒绝、替换SCL失败恢复旧快照、成功替换新资源。测试栈与独立数据库受控清理，不留下生产实例；详见同级SCADA `docs/architecture/IEC61850纳管验证记录.md`，复现脚本为 `tests/tools/run_managed_iec61850.py`。

## 浏览器验证

在自建Forwarder的 `http://localhost:4173/` 刷新并用临时token连接，默认首页、七个导航、首页三个快捷入口通过。状态页原文记录ID `9007199254741009` 未丢精度，旧scope处置预览、原因/确认门禁、跨导航保留与取消通过；没有点击永久丢弃。实际恢复匹配历史修订2为新草稿3，未应用运行配置。自动策略实际启用后等待完整5分钟而不立即删历史，再关闭后next为空；最终中文状态“未启用”正确。浏览器error/warn为空。

桌面截图位于忽略目录 `.build/high-priority-preview/screenshots/`：`queue-maintenance-final.jpg`、`storage-auto-maintenance-final.jpg`。本轮请求390×844覆盖后浏览器仍实际返回1280/1294宽；已恢复覆盖，不能将此调用当成手机响应式通过。此前手机记录保留原批次语境，本轮窄屏需浏览器能力恢复后独立复核。

SCADA独立HTTP入口精确加入该次fixture的loopback Origin，管理TLS继续双向校验。实际登录工程、读取MMS草稿通道和点、新增协议切换/取消、MMS点类型与隐藏104字段通过；点表明确104输入范围的文案已修复并构建。高级文件选择显示4392字节、工程/草稿/节点的精确作用域与完整替换提示，按钮切换为“校验并保存高级工件”。文件选择工具长时间返回后fixture已自动清理，因此人工未点击新增保存或工件保存；这些服务端完整操作由上方真实HTTP链路覆盖。截图 `scada-mms-channel.jpg`、`scada-mms-model-preview.jpg`。

## 候选和持续验收工具

`packaging/freeze_release_candidate.py` 只在新的隔离副本创建三个私有提交及精确候选锁，保存来源指纹、候选manifest和三份Git bundle。原仓库HEAD/索引/refs/config及未提交改动不变；临时Git回归已覆盖上述保护、bundle重建、二进制/换行文件名、缺已提交共享源码、源码变化及输出占用拒绝。候选标记 `candidateOnly=true`、`releaseApproved=false`。

Docker runner使用包内daemon/Web/Qt，独立验收harness须指向同一候选的构建目录。容器为Ubuntu24.04、2CPU/512MiB、非root、只读根、网络隔离；MMS套件覆盖真实双向数据、资源恢复和补发。IEC104持续负载对同一PID验证200点与观测间隔（最大为interval+30秒）、最终等待、分钟采样、RSS/线程/SQLite/队列。有界日志和样本各64MiB，报告保留最近120采样；失败、中断及清理失败不复用旧成功报告。

干净候选实际构建、机器发布门禁和包内短测结果在执行后补记；工具存在本身不是交付成功证明。只有成功实测连续604800秒才标记168小时，短测、SIGKILL、容器重启均不等同物理断电或整机重启。

首次隔离候选的Web build/管理测试暴露共享包解析借用SCADA node_modules的问题；原本机缓存掩盖了缺陷。修复Vite与Node测试的符号链接解析，让peer依赖来自Forwarder自身安装，并重新冻结候选验证；首次失败构建不计成功交付。

第二候选从零构建及19/19 CTest通过（111.10秒），正式机器打包/验证、私有目录真实安装升级回滚通过。包内IEC104容器70秒请求实际连续72.733秒、200点18轮、最大核验间隔4049ms、RSS峰值28912KiB，重连/强杀恢复通过。MMS实际4 passed/0 failed/0 skipped及两方向路径通过，但runner误要求104指标导致报告失败；已修正按MMS真实路径和零失败/跳过摘要判定，旧失败报告保留。最后工具修复后再次冻结/实测，不把只读回放改写为新的真实运行。

## 最终精确候选交付

最终候选在 `.build/high-priority-release-verified/source/`，原源码HEAD/索引保留，仅副本使用 `codex/high-priority-release-verified` 私有分支：

| 仓库 | 候选精确提交 |
| --- | --- |
| Forwarder | `6e128d274952be9b1e116e04abc87f1b80d1b867` |
| Framework | `9b440ba1ab2e9eff67ea065c8684d5ae30222e07` |
| SCADA | `06ea254004e8e02cf98b05bca6701ef53673e89a` |

`release-candidate.json` SHA256为 `1ea4ee586ce25107f042c53752f48cefc56453a510fc29652db608675b84d6e7`，三份HEAD bundle及其摘要保存在 `.source/` 和该manifest。候选从零构建，最终19/19 CTest通过（111.81秒、0失败/跳过），Web95/4通过，精确已提交SCADA来源和跨仓兼容检查通过。

最终包为 `.build/high-priority-release-verified/artifacts/powercomm-forwarder-0.1.0-6e128d274952-20261003T130210Z-x86_64.tar.gz`，SHA256 `f10c91dee393f82a762b28bbbb781e77b97fe98de6649a7a43fb8268fd568301`。实际 `--release`、`deploy.py verify` 均通过；包中没有QtGui/QtWidgets，包内Qt6.10、SQLite和OpenSSL TLS后端实际装载成功。

最后包的私有目录真实安装、升级保留活动修订、回滚数据库、就绪失败恢复程序与数据库、受控退出全部通过；使用合成版本ID触发切换，运行文件未替换成假服务，未调用systemd。MMS Docker实际重新执行通过（4.915秒），两方向标记完整，exit0/零失败/零跳过；不是回放旧报告。对应报告在 `.build/high-priority-release-verified/acceptance/`。

最后IEC104容器报告通过：2CPU/512MiB、200点、同PID连续72.701秒、18轮、实际收到5013个样本（包含后续恢复步骤），最大核验间隔4064ms低于31000ms上限，负载期间RSS峰值28924KiB/6线程、SQLite文件720448字节、outbox无积压。实际窗口速率约49.5点/秒；配置interval=1000ms不等同实际200点/秒，每輪仍逐点核对。全流程98.603秒，两端重连、SIGKILL恢复和受控退出通过，保存3条资源采样。`completed168Hours=false`，不把此结果换称7×24或断电；镜像固定为 `sha256:b2b7ea366714195a1e1c5b2b578ece85c0b3920381a8654d038d9684f009613c`。

机器门禁将包标记 `releaseEligible=true`；候选仍 `candidateOnly=true`、`releaseApproved=false`。冻结验收阶段没有人工生产批准、push或部署，原工作区精确锁仍为旧已入库提交，直接 `verify_dependencies.py` 按预期拒绝缺失已提交共享来源。本段保留冻结后的验收回执；后续配套源码入库见下节，不改写候选源、bundle或包身份。

所有测试容器按本次UUID清理；Forwarder/SCADA/MMS/MySQL测试进程和本轮标签已结束。同源窄屏iframe夹具被既有安全头正确拒绝，未削弱安全头，临时夹具文件已删除；本轮390×844浏览器覆盖未生效的限制仍保留。

## 配套源码入库（2026-10-03）

用户授权提交推送后，原仓库配套改动分别形成 Framework `954a6ed50f6c85c591efa8ffce0fb07985d24f72` 与 SCADA `e77b8a1d125e07167f2b26d806fbedfcc5287b62`，Forwarder 的 `packaging/dependencies.lock.json` 锁定这两个提交及已验证的契约/共享包摘要。提交前只读核对三个原工作区与冻结候选的全部非忽略源码及执行权限；除依赖锁和追加验收文档外一致，没有候选外代码差异。

新锁的 `verify_dependencies.py` 检查通过：两个依赖仓库干净且HEAD精确匹配，锁定SCADA提交包含必要源码，兼容矩阵及全部契约/共享包摘要匹配。

配套提交与上节私有候选提交不同；原有干净构建、包与短测证据继续归属于上节明确记录的候选，不把源码提交推送改写为新的打包、远程CI或现场验收。

## 仍需独立证据

物理IED互操作、目标CPU/glibc ABI与容量、真实断电/整机重启、168小时连续运行、人工配套评审和受信任远程CI仍需独立环境/记录。MMS控制、GOOSE/SV、数组及其他未支持类型不因本轮数据接入而成为已交付能力。未收到现场设备与测试窗口，不能编造这类验收结论。
