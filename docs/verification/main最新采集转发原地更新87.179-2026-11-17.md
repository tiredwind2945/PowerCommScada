# main 最新采集转发服务原地更新 87.179（2026-11-17）

用户要求先将全部最新代码提交推送 main，再以非 Docker 方式更新 172.18.87.179。部署的源码提交为 `6698af2dd0c877246afca3e5c84e8576cbb65f2d`，远端 main 已核对；Framework 为 `e056af53179cebd51343330f6c2ea052a35441bf`。从干净隔离源码构建 Release 包 `/tmp/powercomm-forward-main-6698af2d.tar.gz`，SHA-256 为 `f5a771d36fc5f12ae711211b741ef2d24f6282e0d3ac1af6872e210fde79584c`，Web 构建为 625 模块、40 资源。

产品是本机采集转发配置：管理服务与采集转发进程由 systemd 用户服务运行，数据使用现有 SQLite，无 Docker 或 MySQL。目标系统的 glibc 版本较低，新管理程序安装至 `program-main-6698af2d` 后沿用目标既有的私有 glibc，通过 patchelf 设置解释器和 RPATH，不改系统库；因此目标 ELF 与原包管理程序摘要不同。切换前保存了原用户服务单元 `powercomm-local-platform.before-main-6698af2d.service`。转发程序的包内摘要与线上完全一致，未重启转发服务或 HTTPS；只重启管理服务，已有登录会话会失效。

切换前后 SQLite quick_check 均为 ok，generation 1、SHA `2b8878ce04ee23d31f50949e57ef54ca1562acfcfd3a153fd351b6077e6ef333`、79 通道、168744 点、0 目的端及 0 映射保持。切换后管理服务 PID 22413、转发 PID 33848、HTTPS PID 33851，三者 active；转发和 HTTPS PID 与切换前一致。HTTPS 系统指标采样正常，显示管理与采集转发两个正确进程及 CPU/内存；浏览器系统信息页面正常、无页面错误并退出验收会话。真实点表首通道目录共 2136 条，第一页 50 条约 0.233 秒。用户明确允许读取实时值后，WSS 抽查一个运行通道，收到 1 点快照且该点有当前值。

实际业务状态仍为 degraded：采样时 76 通道 disconnected、1 initializing、2 running；未修改通道或现场配置，不能仅凭服务启动推断现场链路均正常。未执行用户实际点表保存并生效、整机重启或长稳测试。

验证：系统信息原生测试 11 项、LocalForwardModelTests 25 项通过；点维护分页相关前端 3 文件及两项原生专项通过；最终包隔离 HTTP、断线重连、通道故障隔离和浏览器完整复测通过。首次完整包浏览器测试失败，独立及完整复测通过，原因未确定。全量 Web 220 文件中 218 通过，2 项既有失败分别为 app-shell-render SVG 加载器及 iec104-ranges 断言，未计通过。
