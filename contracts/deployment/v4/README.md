# 历史 SQLite 实例部署记录 v4

v4 记录原 Linux `unconfigured/combined/user` 部署。新部署使用 v5 安装器并在安装时确定业务。 [部署 v5](../v5/README.md)

`dataDir/scada/instance.sqlite` 是入口设置和业务选择权威。平台配置和凭据引用仅在辅控/集控选定后读取。部署健康中的入口进程就绪不代表工程发布、节点首值或设备运行就绪。旧普通 ZIP 维护恢复和 systemd 路径不接受新实例。

当时的首次设置入口默认是 `http://127.0.0.1:8000/`。采集转发使用本机配置，辅控与集控在业务选定后读取原 MySQL 和节点配置。
