# 交付依赖锁

`dependencies.lock.json` 是产品与外部 Framework 的唯一交付锁；版本、修订和兼容摘要保持原值，不因路径整理升级发布资格。

```sh
python3 packaging/dependencies/verify_dependencies.py --framework-dir /absolute/path/to/powercommframework
```

验证要求已提交的产品输入、干净来源、精确 Framework 修订和 reviewed 基线；开发候选不能通过修改一个发布标记绕过这些检查。

当前开发候选固定 Framework `6bfb15343d0b7dfd637898dbb6cd1b4f90eabbc8`，
可从 Framework 原仓远端分支 `codex/scada-typed-control-v2` 获取。
该版本提供 Forward 内部控制执行器编译必需的 `POWERCOMM_APP_TYPED_CONTROL_V2`；
不能使用尚不含该 API 的旧 Framework main 或旧 SDK。已有 Framework 克隆可执行：

```sh
git -C /absolute/path/to/powercommframework fetch origin codex/scada-typed-control-v2
git -C /absolute/path/to/powercommframework switch --detach 6bfb15343d0b7dfd637898dbb6cd1b4f90eabbc8
```

切换前应保存该依赖工作区的修改，并将 Framework App 与产品静态消费者一起重建。
`releaseBaseline` 仍为 `development-candidate`，类型化 API 不表示已开放产品设备控制。
开发候选的结构兼容检查可使用：

```sh
python3 contracts/compatibility/verify_compatibility.py --framework-dir /absolute/path/to/powercommframework
```

## Web 服务编译依赖

`minimumBoostVersion` 规定构建环境提供的 Boost 下限，当前为 1.83。Linux 可使用发行版开发包（例如 Ubuntu 24.04 的 `libboost1.83-dev`）。Windows 使用与 MSVC 2022 环境匹配的 Boost 开发目录。默认搜索路径之外的安装可在 CMake 配置时传入 `-DBoost_ROOT=/path/to/boost`，或预先设置同名环境变量。头文件和库由构建机准备，CMake 不联网获取。

Asio 和 Beast 使用头文件模式，两个服务通过 `powercomm_network` 私有链接 OpenSSL 3 的 SSL、Crypto 和平台线程库。配置输出记录 Boost 版本和来源，构建目录的 `web-transport.txt` 记录 Boost 与 OpenSSL 版本，随两个组件安装。新包在收集动态依赖时拒绝 Qt HttpServer、Qt WebSockets 和 Boost.System 运行库。历史包的完整性检查仍沿用原清单。测试专用的 Qt HTTP 模拟控制口和 WebSocket 客户端随测试选项启用。
