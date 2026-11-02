# 干净源码首版发布验收（2026-09-26）

> 历史记录：本文件从旧 Forward 仓库迁入，以下日期、源码提交、包摘要、命令和测试结果保留原执行语境，不构成 2026-10-11 单仓迁移后的重新验收。原 `tests/`、`packaging/`、`web/` 已分别迁至本仓 `tests/forward/`、`packaging/forward/`、`web/forward/`；当前构建入口见 [Forward 模块说明](../README.md)。

## 发布结论

本轮从三个隔离、干净的 Git 工作树构建，未引用原工作区未提交的 Core 改动或 SCADA 本地服务配置。正式 `--release` 打包成功，manifest 的 `releaseEligible=true`。此字段证明源码与依赖满足发布检查，不替代现场及长期稳定性验收。

| 源码 | 固定提交 |
| --- | --- |
| Forwarder | `b111cce9a1bbf3894e73114d62794e9f31c99d72` |
| Framework | `f4af59f96b9ef8e0f4b562a226fe148de278ee25` |
| SCADA | `ae99c91144dd52875ffc503debd57edda3301119`（`codex/managed-release-integration`） |

SCADA 集成分支包含单节点首次/二次发布、明确回退处理及实际浏览器/MySQL 验收脚本；依赖锁直接记录提交。原 SCADA main 和其他任务的工作区保留，不通过覆盖工作区完成集成。Framework 原有未提交 Core 扩展不属于本次依赖。

包名：`powercomm-forwarder-0.1.0-b111cce9a1bb-20260926T064450Z-x86_64.tar.gz`。
SHA-256：`e9e5568306be08427a8590f0d560bc9e5fe36f7a466aadd5fc89b1933af30507`。
本机包位于 `.build/delivery-artifacts/release/`，汇总为 `.build/release-validation/report.json`。验收证据和包为本地产物，不提交 Git。

## 本轮补齐

- 打包拒绝其他 checkout 的 CMake 构建目录；正式包要求 Release，并执行 `npm ci` 与 Web 重建，不能以 Git 干净代替静态产物新鲜度证明。
- 封包前再次核对三个仓库的修订、状态与差异摘要，构建期间源码变化则拒绝生成包。
- 纳管升级新增 `--readiness systemd`：只接受 Type=notify、active/running、成功状态和有效主进程，不访问不存在的本地 HTTP 管理接口。升级失败仍恢复旧程序和数据库，再确认 READY。

## 实测结果

- Forwarder CTest 5/5；最终打包/部署回归 24/24；Web Sites 4/4、管理客户端 9/9。
- 干净 SCADA Release 构建常规回归及首次发布独立进程共 45/45。
- 临时真实 MySQL 8 仓储、迁移和故障回归通过；200 点三轮 600 条 SOE 的 TLS 确认丢失、持久化失败和进程恢复通过，无重复入库。
- Chrome 经真实生产 Application 验证首次发布、失败回退、二次发布、双方重启和撤权；另确认 7 条 SOE 持久化、时标保留、Forward 队列排空。
- Ubuntu 24.04/amd64、2 CPU/512 MiB 容器：一个 IEC104 采集、一个转发、200 点、5 轮通过；2413 个样本，两端重连与进程强杀恢复通过，耗时 44.877 秒。轮次时长不是单点延迟指标。
- 同一包真实 systemd 8 项通过，新增纳管 CLI 升级、回滚及 ExecStart 失败恢复；含凭据加载、SCADA 离线快照恢复和写线程 Watchdog。临时账号和服务已清理。

上述 systemd 的 A/B 为同一包的合成版本，不代表跨 schema 升级。没有整机重启、物理断电、真实设备或 7×24 结果。SOE 确认仍为原始输入 locallyPersisted，不是告警/历史/通知消费者 targetCommitted。

## 复现

在相邻目录分别 checkout 表中三个完整提交，按 [打包说明](../../../packaging/legacy/forward-v1/README.md) 构建 `linux-ci`，执行：

```sh
python3 packaging/build_linux_package.py --build-dir .build/linux-ci --release
python3 tests/docker_acceptance.py --sudo --package <生成的包> --rounds 5
sudo python3 tests/systemd_acceptance.py --run-systemd --package <同一个包>
```

SCADA 使用本轮 Framework 的安装产物构建，设置 `POWERCOMMSCADA_WITH_FRAMEWORK_APP_VALIDATION=ON` 与 `POWERCOMMFORWARDER_TEST_EXECUTABLE`，再执行集成分支中的 `tests/tools/run_minimal_loop.py --build-dir <构建目录> --events --browser /usr/bin/google-chrome`。环境与依赖详见该分支 `tests/e2e/README.md`。

旧的 [纳管/systemd 验收](managed-systemd.md) 和 [独立首版记录](standalone-iec104.md) 保留其当时包摘要及未提交限制；当前干净发布结果以本记录为准。
