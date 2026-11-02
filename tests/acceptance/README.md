# 验收 runner

此处存放联合链路、数据库、安装包及容量验收编排脚本；`test_*.py` 检查编排和报告边界，不等价于跑过真实场景。

安装包验收 `run_unified_deployment.py` 保留精确 schema、表集合、参与器及关键列核验。当前基线为 schema 46，新增 `logical_points.state_semantics`；不通过忽略差异或模糊最低版本放行。

浏览器代码和场景数据见 `tests/e2e`，模拟器/代理和运行时辅助见 `tests/support`。可复现用法见[测试入口](../README.md)、[E2E](../e2e/README.md)及[性能说明](../performance/README.md)。
