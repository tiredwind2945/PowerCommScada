# 测试入口与职责

| 目录 | 职责 |
| --- | --- |
| `unit` | C++ 单元测试 |
| `contracts` | 契约/schema、部署边界及测试注册检查 |
| `integration` | 原生服务、协议与数据库集成测试和夹具 |
| `forward` | Forward 专项原生/API/协议回归 |
| `web` | 原生 Web 模块与模拟宿主回归；React 测试仍在 `web/tests` |
| `e2e` | 浏览器驱动及完整场景目录，共用此处 Playwright 依赖锁 |
| `acceptance` | 联合验收、安装包与容量 runner，及 runner 自身单元检查 |
| `support` | 安装运行时、模拟设备、提交故障代理、报表和跨端校验支撑 |
| `fixtures`、`simulators`、`performance` | 固定输入与专项使用说明 |

默认入口为根 CTest；Web 全套为 `npm --prefix web test`。`test_test_registration.py` 使用 CTest 实际命令清单核验 Python TestCase 注册及直接执行入口。测试中需要本机临时监听或真实库的项目依赖对应环境；跳过不能计为通过。

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
python3 -m unittest discover -s tests/acceptance -p 'test_*.py'
python3 -m unittest discover -s tests/support -p 'test_*.py'
```

运行真实验收前阅读 [E2E 说明](e2e/README.md)和 [性能说明](performance/README.md)，仅使用授权隔离环境。开发页面预览和人工评审工具位于 `tools/dev`，运维 CLI 位于 `tools/ops`，不再新增 `tests/tools`。
