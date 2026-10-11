# SCADA 纳管与 systemd 验收

> 历史记录：本文件从旧 Forward 仓库迁入，以下日期、源码提交、包摘要、命令和测试结果保留原执行语境，不构成 2026-10-11 单仓迁移后的重新验收。原 `tests/`、`packaging/`、`web/` 已分别迁至本仓 `tests/forward/`、`packaging/forward/`、`web/forward/`；当前构建入口见 [Forward 模块说明](../README.md)。

范围：独立 IEC104 首版之后的增量。SCADA 是配置唯一权威；本地 Web 管理与纳管入口互斥。测试使用本机 Ubuntu 24.04、Qt 6.10.0、真实 MySQL 8、双向 TLS、IEC104 模拟设备；不是工业设备互操作或长期稳定性验收。

## 纳管配置

- Prepare 校验候选工程及点流映射，不停止已有工程。Activate 才全工程停启，有通信中断，不宣称无缝热更新。
- 新工程 Running 且本地快照原子提交后报告 Applied。启动超时、启动失败或快照提交失败，恢复上一已提交运行模型；确认旧工程 Running 后返回 Failed / ACTIVATION_FAILED 和旧实际修订。
- 回退失败、首次应用失败没有可恢复旧工程时报告 ActualUnknown。激活过程中连接断开仍完成本地事务，重连报告实际已提交版本；不能把丢失回执直接视为 SCADA 已发布成功。
- SCADA 的发布任务、权限重验、数据库提交及刷新旧实时视图沿用其生产发布入口。

## SOE 输入持久化

Forwarder 每次只发送一个批次（最多 50 条、受 Welcome 字节限额约束）。事件 ID、流 ID、序号跨 TLS 重连和进程重启稳定；事件自身保留发生时的配置修订、品质、源/接收时标和设备原生标识。

SCADA 校验机器身份、会话、工程/节点/当前配置，以及每条事件所属的已发布历史修订、点/绑定/通道和数据类型。接收任务最多 16 个，每个会话只允许一个事件批次待提交；数据库操作在工作线程。MySQL `event_inputs` 与 `event_input_streams` 在同一事务保存原始输入、去重约束及连续水位；重复内容允许重试，身份冲突或序号缺口拒绝。

只有事务提交成功后返回 `locallyPersisted`；发送方再次核对实例、会话代次、流、实际已发送水位与检查点，然后提交本地删除。`received` 不删除，数据库失败或确认丢失保留队列重传。队列满仍明确拒绝新事件，不承诺输入零丢失。

这证明原始事件已交给 SCADA 可恢复输入仓储；不代表告警、历史、通知等业务消费者已处理，未发送 `targetCommitted`，补发也不触发控制动作。点值流仍使用 `received` 与重连全快照。

MySQL 迁移 v17 为两张表。Kingbase/达梦提供迁移输入但未做实库验证。`event.inputs` 完整备份参与器保留事件身份；工程导入/克隆丢弃这些运行数据，完整恢复按顺序经仓储重建水位，不能导入领先于可恢复输入的确认水位。

## systemd

`powercomm-forwarder.service` 用于独立 Web 模式；`powercomm-forwarder-managed.service` 用于纳管模式，两者互斥。纳管证书/私钥用 systemd LoadCredential 传递；`managed.env.example` 只存节点、目标地址与首次激活开关。已有快照成功恢复或首次认证准入后发送 READY；SCADA 断线后继续采集，不用上游在线状态驱动重启。

真实 systemd 测试使用独立临时服务、账号、安装与状态目录，测试后清理。它实际验证启用配置、Type=notify 就绪、SIGKILL 自动重启、SIGSTOP 导致 Watchdog 重启、正常升级、回滚数据库、新包 ExecStart 失败恢复、SIGTERM 退出。测试包 A/B 是同一真实运行包的合成版本标识，不代表跨数据库 schema 升级。没有重启宿主机，不能把 enable 验证写成已实测整机重启。

## 复现

```sh
cmake --build --preset linux-ci
ctest --preset linux-ci --output-on-failure
python3 packaging/build_linux_package.py --build-dir .build/linux-ci
sudo python3 tests/systemd_acceptance.py --run-systemd --package <本轮包>
```

SCADA 构建需启用 Framework/app 校验，并将 `POWERCOMMFORWARDER_TEST_EXECUTABLE` 指向本仓最新构建。真实数据库和浏览器测试：

```sh
python3 tests/tools/run_minimal_loop.py --build-dir .build/linux-framework-validation --events --browser /usr/bin/google-chrome
```

该命令位于 SCADA 仓库，仅初始化临时独立 MySQL 数据目录，不使用或迁移现有数据库。事件专项测试覆盖 200 个 TI=30 点、三轮共 600 条 SOE、提交后确认丢失、持久化不可用、Forward 强杀恢复和 SCADA 入站重开；浏览器测试补充真实 Application 发布/替换/回滚、MySQL 原始输入与本地队列排空。最终结果与包摘要记录在本仓 `.build/acceptance-results/`。

## 本轮结果（2026-09-26）

- Forwarder CTest 5/5、SCADA 回归 44/44、真实发布进程测试、Framework App 2/2、Web 构建及 Sites 4/4、管理测试 9/9 全部通过。
- 真实 MySQL 仓储及双向 TLS 测试通过：200 点、600 条 SOE，经确认丢失、注入持久化失败及进程恢复后无重复入库。生产 Application 浏览器链路另确认 7 条原始 SOE 入库，Forwarder 持久队列排空。
- 真实 systemd 的 7 项验收通过，包含纳管单元 LoadCredential、SCADA 离线时恢复 IEC104 快照，以及经过 SQLite 写线程和主线程后的 Watchdog 心跳推进。测试服务和账号已清理，未保留常驻生产实例。
- 同一最终包在 Ubuntu 24.04/amd64 Docker 中通过一个采集、一个转发、200 点、5 轮验收，覆盖两端重连及进程崩溃恢复；收到 2413 个样本，最慢完整 200 点轮次 4052 ms（本机测试值）。

包：`powercomm-forwarder-0.1.0-b5cbf5999a05-20260926T053427Z-x86_64.tar.gz`。SHA-256：`327ea9c734d8e93b33a6e4a8905d2c9ed48b1aade08dd76d03df1c7709c9b5fe`。汇总证据为 `.build/acceptance-results/managed-report.json`，systemd 与 Docker 明细分别为 `systemd.json`、`managed-docker/report.json`。

该验收包生成时包含未提交源码，包中如实标记 `releaseEligible=false`，后续提交不改变此包属性；正式发布仍需从完整、干净的源码重建。上述验收不涵盖宿主机重启、真实工业设备或 7×24 稳定性。

本次提交将 Forwarder 纳管/systemd、Framework App 毫秒修复及 SCADA 事件持久交接分别入库，并更新依赖锁。Framework Core 与 SCADA 其他任务的首次/二次发布、混合浏览器脚本仍保留未提交；上文全链验收使用的是当时完整工作区，不代表依赖锁所指向的提交已包含这些其他任务改动。
