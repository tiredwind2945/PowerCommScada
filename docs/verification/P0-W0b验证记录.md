# P0 / W0b 构建与外部能力验证记录

**验证日期：2026-09-21｜环境：Windows x64 / MSVC 19.44 / CMake 3.24.2 / Qt 6.10.3 `msvc2022_64`**

> 本记录只描述本次实际执行结果。通过本机构建和模拟对端测试不等于真实设备互操作、Linux 部署、长期稳定性或产品发布许可已验证。

## 1. PowerCommSCADA 基线

将 `CMakePresets.json` 的 schema 调整为 CMake 3.22+ 可读取的版本，并以 `QT_ROOT` 映射 `Qt6_ROOT`，不再硬编码 Qt 安装目录。执行：

```powershell
$env:QT_ROOT = 'C:\Qt\6.10.3\msvc2022_64'
cmake --preset windows-msvc-qt6 --fresh
cmake --build --preset windows-msvc-qt6-debug --parallel
ctest --preset windows-msvc-qt6-debug
```

结果：6 项单元测试、1 项应用集成测试和 1 项 MySQL 实库测试通过。新增测试覆盖身份授权/工作区判定、持久化公共契约、迁移连续版本与摘要防篡改、MySQL 方言、工程包参与器/引用重写；应用集成测试使用操作系统分配的回环端口，验证组合根启动、`GET /api/v1/health`、404/405 统一错误载荷、模块与传输检查，以及幂等停止。Release MySQL 测试使用专用本地测试账号，确认 QMYSQL 插件加载、MySQL 8.0.46 登录、版本/字符集/事务能力探测、迁移版本/审计表和命名锁；凭据仅保存在 Git 忽略的本地配置中。实际服务进程另行返回 HTTP 200，并在 Ctrl+C 后记录传输停止和应用停止。

## 2. PowerCommFramework

| 项 | 结果 |
| --- | --- |
| 源码提交 | `7eda9d20f64f1296947b671a28b4d83958e8425d` |
| 构建 profile | `QT6_LIBIEC61850`，Release |
| Core/App | 构建成功 |
| Foundation | 仅启用 Logging 的裁剪组合构建成功；完整默认组合未通过配置 |
| 自动化测试 | 30/30 通过，总耗时约 180 秒 |
| 公共头/安装消费 | `powercomm_public_headers_test` 已构建；Core 与 App 安装消费测试通过 |

App 测试实际覆盖 `ProjectRuntime`、`ChannelManager`、`PointRuntimeStore`、映射、超时/代次/背压，以及以下本机模拟线级路径：

- Modbus TCP Client/Server 轮询、读写和位表；
- UDP v2 批次、确认、去重、重试、乱序确认和重启代次；
- IEC104 ↔ IEC104、IEC61850 ↔ IEC61850，以及 IEC104/IEC61850 双向跨协议转发；
- IEC104 输入质量与时标归一、IEC61850 缺失源时间不补造、显式读取缺质量时降为可疑。

尚未关闭的环境边界：

- 完整 Foundation 默认组合需要 libsodium 1.0.18+；本机 vcpkg 当前未安装任何包，因此 Crypto/License/Updater 未构建和测试。
- 本机未发现 WinPcap，构建明确裁剪以太网 HAL，不能据此声明 L2 GOOSE/SV 可用。
- 所有协议结果来自仓库自动化模拟对端，不替代真实设备、Linux、TLS、长期运行或性能验证。

## 3. PowerCommForwarder

| 项 | 结果 |
| --- | --- |
| 源码提交 | `c328ddf5308067da8f9b4a6a906cb91dd630bd37` |
| Core 来源 | 显式指定 `D:/Code/PowerCommFramework/core`；默认的 `../powercommcore` 不存在 |
| 构建 | `powercommforwarder` Release 目标成功 |
| 运行 | 输出版本并进入 Qt 事件循环 |
| 测试 | CTest 发现 0 项，不得表述为测试通过 |

当前 `src/CMakeLists.txt` 的可执行目标只链接 Qt Core/Network，没有链接 `PowerComm::App` 或任何 Core 业务目标；`src/app/main.cpp` 只创建 `QCoreApplication`、打印启动日志并进入事件循环。因此本次结果确认它是可运行入口骨架，不是已交付的采集/转发服务。

## 4. 阶段判断

W0b 从“纯静态推断”推进为“Core/App 已真实构建并通过模拟协议回归”，但尚未关闭。关闭 M0 前仍需：

1. 补齐 libsodium 后验证完整 Foundation 组合；
2. 在授权环境完成至少一种真实设备或独立协议模拟器的互操作，并记录断线重连与控制边界；
3. 按 D1 在 Forward 仓库链接 Framework/App 并补服务生命周期、配置和北向契约；
4. 完成 Linux、许可与依赖清单验证。
