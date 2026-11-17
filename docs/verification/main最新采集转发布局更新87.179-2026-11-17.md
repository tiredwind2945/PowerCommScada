# main 最新采集转发布局更新 87.179（2026-11-17）

用户要求将已有全部修改提交推送 main 后更新 172.18.87.179。服务源码 `0ce6566f1a366fbca74c41ecb3398e9f4d969cee`、Framework `9a44409ab13d45c60aa390f683dbd8a115f5ca4d` 均为已推送干净提交；从隔离源码构建 Release 本机采集转发开发包，SHA-256 `922e4ac17ee91e7722a0f683e3abf0687bbb2cc4cf012f3f09e313bdb8d2196c`，不是正式发行包。

现场管理服务切换至 `/home/epacs/powercomm-native-20261117/program-main-0ce6566f`，使用既有私有 glibc 解释器；旧服务单元及权限为 600 的 SQLite 在线备份分别保留为安装根目录下 `powercomm-local-platform.before-main-0ce6566f.service` 和 `data/forward-config.before-main-0ce6566f.sqlite`。转发程序与原运行版本 SHA 一致，转发 PID 10089 和 HTTPS PID 33851 未重启；管理 PID 38733，三服务 active、NRestarts 0。管理重启导致已有登录会话失效。

切换前后 SQLite quick_check ok，generation 1 和摘要 `2b8878ce04ee23d31f50949e57ef54ca1562acfcfd3a153fd351b6077e6ef333`、79 通道、168744 点、0 目标和映射保持。浏览器系统信息、转发配置及新增目标对话框验证通过，取消对话框且未保存；首屏未下载完整配置。首次网页验收点击过早，在初始化默认导航完成后页面回到采集配置，未计通过；等待采集配置就绪后复测通过。依用户此前授权，WSS 抽查运行通道 1 点有当前值；通道状态 76 disconnected、1 initializing、2 running，用户已确认断线为现场实际。

4 个相关 Web 测试文件通过；最终包隔离 HTTP、通道断线恢复、浏览器新增目标及选点保存通过；目标机临时双进程和系统采样通过。原全量 Web 测试既有 SVG loader 和点数上限断言失败，本轮未重跑；没有在现场创建或保存转发目标、整机重启或长稳测试。
