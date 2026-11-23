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
