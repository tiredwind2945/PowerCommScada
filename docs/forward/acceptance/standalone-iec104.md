# 独立 IEC104 首版交付与验收

> 历史记录：本文件从旧 Forward 仓库迁入，以下日期、源码提交、包摘要、命令和测试结果保留原执行语境，不构成 2026-10-11 单仓迁移后的重新验收。原 `tests/`、`packaging/`、`web/` 已分别迁至本仓 `tests/forward/`、`packaging/forward/`、`web/forward/`；当前构建入口见 [Forward 模块说明](../README.md)。

## 约定与使用

用户确认 Ubuntu 24.04 Docker + Qt6 为首版环境，一个采集通道、一个转发通道、200 个辅控点；SCADA 纳管另行验收。本版选择 100 个 TI=1 单点遥信、100 个 TI=13 短浮点遥测，检验值、品质、公共地址和 IOA。

1. 按 [打包说明](../../../packaging/legacy/forward-v1/README.md) 生成或验证包，解包后运行 `bin/powercomm-launch --management-port 8080 --data-dir <独立可写目录> --web-root <包目录>/web`。
2. 默认管理地址为本机 `127.0.0.1:8080`。从数据目录 `management.token` 获取令牌，在 Web 输入；远程监听须配置 TLS。
3. 在“设置 → IEC104 首版配置”填写设备地址/端口/公共地址、转发监听地址/端口/公共地址。填入或导入 CSV，默认 200 点仅为待编辑示例，尚未运行。
4. 点表表头为 `id,name,type,inputIoa,outputIoa`；类型为 1 或 13，ID 与方向内 IOA 不重复。点击“生成待保存配置”，检查工程，依次保存草稿、校验、应用。应用会停止旧工程，失败恢复旧版本。
5. 用“采集/转发”查看实际状态和计数，“点表”查看当前值与品质，“日志”查看运行错误与独立审计并导出诊断 JSON。可导出工程备份，升级/回滚按打包说明操作。

## 可复现验收

```sh
npm --prefix web run build
npm --prefix web run test:sites
npm --prefix web run test:management
cmake --preset linux-ci -DCMAKE_PREFIX_PATH=/home/epacs/Qt/6.10.0/gcc_64
cmake --build --preset linux-ci --parallel 2
ctest --preset linux-ci
sh packaging/build-linux-package.sh --build-dir .build/linux-ci --output-dir .build/delivery-artifacts
python3 tests/docker_acceptance.py --sudo --package .build/delivery-artifacts/<package>.tar.gz --rounds 100
```

Docker 使用已存在的 `ubuntu:24.04`，不下载、不联网、不触及其他容器。它以非 root 运行，根文件系统只读，移除全部 capability，限 2 CPU、512 MiB 内存；只挂载运行包与独立测试程序。容器里没有宿主源码/Qt SDK/Node/Nginx。QtTest 是测试对端的单独依赖，不计入服务包。

验收通过实际 REST 生成 200 点工程并保存、校验、应用，源模拟器 → Forwarder → 目标客户端走真实 IEC104 TCP。默认 5 轮可作回归；`--rounds` 可延长运行。每轮等待 200 点值/品质全部相符；生成端遵循异步发送结果，发送窗口满时等待，不把请求 ID 当成功。总轮时长包含源端节流、协议窗口与测试等待，不能当作单点转发延迟。

故障包括源停止/重启、目标客户端断开期间持续更新并重连总召、Forwarder SIGKILL 后从数据库恢复有效版本，再次获取所有当前值，以及最后 SIGTERM 受控退出。当前值在积压时允许按 Binding 合并为最新值；合并计数不是 SOE 恰好一次证明。离线期间失效品质与恢复后新观测分开，未采集值显示 null。

## 修复与证据

- IEC104 Server 适配器对暂时发送失败在 2 秒内有界重试，无客户端时保留模型供总召；不宣称远端持久确认。
- IEC104 Client 已断开时再停止也报告停止完成。
- ChannelManager 已进入过 Running 的客户端离线允许继续重连，新的 Connecting 获得新的 Ready 预算，避免长运行后误用初次启动时间。
- READY/WATCHDOG/STOPPING 通知已由真实进程和 Unix 通知套接字验证，SIGSTOP 时停止心跳、SIGCONT 后恢复。没有在宿主注册或启停 systemd 服务。
- CSV/JSON 配置、版本冲突、端口冲突失败恢复、回滚、单写进程、鉴权、日志重启保留、诊断令牌隔离均有进程测试。
- 升级/回滚/中断恢复工具的 17 项测试在临时目录注入服务控制器，覆盖程序与数据一起恢复；不冒充真实 systemd 部署记录。

额外运行 `tests/delivery_acceptance.py --package <包>`，用包内真实进程在临时目录完成安装、成功升级、回滚数据库，以及新版本就绪失败恢复旧程序与数据库。测试副本使用两个合成版本 ID，运行文件保持原包内容，不表示跨数据库 schema 版本迁移或真实 systemd 已验收。结果见 `.build/acceptance-results/delivery.json`。

最终包名、SHA-256、实测轮数/时长以 `.build/acceptance-results/report.json` 为准；详细逐项结果在同目录 `iec104.log`，Qt/SQLite/TLS 装载结果在 `runtime-probe.log`。

## 发布边界

这是用户指定环境与规模的独立首版验收，不等于全部产品需求。SCADA 纳管/事件持久确认、其他协议专用表单、多管理员权限、遥控和带时标 SOE 全链路、真实设备互操作、物理断电和 7×24 连续稳定性另行验收。短测与多轮测试不能替代实际 7 天运行。

当前源码保留用户已有未提交修改，包如实记录源码与依赖差异，`releaseEligible=false`。提交并锁定经确认的 Forwarder 与 Framework 版本后，使用干净 checkout 和 `--release` 重建，才能得到正式受控发布包；不能只改 manifest 标记。

本轮修复同时涉及同级 Framework 的 App 通道管理器与 IEC104 适配器，必须与本仓配套构建。限定 App 目录的补丁保存在 `.build/delivery-artifacts/framework-app-production-fixes.patch`；原有 Core 未提交改动均保留。

## 2026-09-26 最终实测结果

- 环境：本机 Docker `ubuntu:24.04` / amd64，镜像 ID `sha256:b2b7ea366714195a1e1c5b2b578ece85c0b3920381a8654d038d9684f009613c`，包内 Qt 6.10.0；容器 2 CPU / 512 MiB。
- 包：`powercomm-forwarder-0.1.0-c02e2990fff9-20260926T041528Z-x86_64.tar.gz`，Release 构建，源码未提交所以 `releaseEligible=false`。
- SHA-256：`016139762cd2ef1ac112e507200bf0ec85d518eaa4ead6d94f1830880cbd1804`。
- 100 轮 × 200 点通过，实际 425.918 秒，收到 21413 条样本；采集重连、目标重连、崩溃恢复和受控退出全部通过。最慢整轮 4065 ms，包含源模拟器节流，不是转发延迟指标。
- 运行中资源快照：9.68 MiB / 512 MiB、CPU 3.10%、10 个线程/进程计数；这是单次 Docker 统计快照，不是峰值或容量上限。
- Release CTest 5/5 通过：运行时 31、队列 8（QtTest 均含初始化/清理）、API 16、打包故障 17，以及真实 IEC104 进程验收；Web 客户端 9、Sites 4；Framework App 两组通过。
- 新增 API 契约核验：16 个真实进程场景、27 种响应通过；真实包升级/回滚/就绪失败恢复通过。
- 第一次 100 轮测试在 300 秒被 QtTest 默认函数时限中断。已为长轮次脚本设置显式测试时限后重跑通过；产品运行超时未放宽，原始记录保存在 `attempt-default-timeout/`。

此轮证据达到用户确认的最小首版环境与规模。实际 systemd 部署、干净源码正式发布和 7×24 验收不包含在上述通过结论中。
