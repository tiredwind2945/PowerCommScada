# main 全部修改更新 87.179（2026-11-17）

按用户要求，将工作区 33 文件修改提交并推送 main（源码提交 `99d82e5456dc8af3e3a360065f9377ff618230e5`），再从该干净提交构建 Release 非 Docker 本机采集转发包。包 SHA-256 `0b66aae7cfb5184d7106844aac93836e01428283241c05e197003da8d6ad40f6`，Framework `e056af53179cebd51343330f6c2ea052a35441bf`，625 Web 模块、40 资源。目标目录 `program-main-99d82e54`，针对目标系统使用既有私有 glibc 修正 ELF；旧服务单元保存为 `powercomm-local-platform.before-main-99d82e54.service`。

管理服务已更新并重启，PID 45027。转发二进制 SHA 与原运行版本一致，转发 PID 33848 和 HTTPS PID 33851 均未重启；三服务 active。SQLite 前后 quick_check=ok，generation 1、摘要 `2b8878ce04ee23d31f50949e57ef54ca1562acfcfd3a153fd351b6077e6ef333`、79 通道、168744 点、0 转发目标和映射保持。未修改用户业务配置，管理服务重启使既有登录会话失效。

目标机隔离空配置实例双进程和系统指标通过；线上浏览器系统信息正常、采集配置与转发配置首屏未请求完整配置，点维护首页 50 行，12px 页签间距；用户授权后抽查运行通道 WSS，1 点快照有当前值。采样时通道 76 disconnected、1 initializing、2 running，整体 degraded，未改配置或重启以掩盖现场状态。

6 个相关 Web 测试文件及原生模型 25 项全通过；安装包隔离 HTTP、断线恢复、通道隔离和浏览器流程通过。此前全量 Web 220 文件中 218 通过，app-shell-render 的 SVG loader 和 iec104-ranges 既有断言各一项失败，不计通过。未在真实工程执行点表保存、清空或转发修改，未测整机重启、线上长时间闪烁或长稳。
