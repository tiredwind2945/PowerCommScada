# 测试支撑

集中存放跨验收 runner 复用的已安装运行时定位、模拟设备、MySQL 提交故障代理、CTest 跳过报告和点名识别跨端一致性工具。这里只为测试提供支撑，不被生产服务导入。

`installed_runtime.py` 保留安装包来源及运行证据校验；`mysql_commit_proxy.py` 仅用于授权隔离故障注入。`report_ctest_skips.py` 区分真实通过和跳过，不以脚本退出成功掩盖未覆盖环境。
