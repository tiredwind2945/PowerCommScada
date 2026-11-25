# SQLite 实例部署记录 v4

v4 只用于新的 Linux `unconfigured/combined/user` 安装。它复用统一产品包，安装清单继续记录 Forward 与 Scada；运行时只先启动 Scada 的 `--instance` 入口，由该入口在业务选定后监督对应子进程。不能用 v4 标记覆盖已有 v2/v3 记录。

`dataDir/scada/instance.sqlite` 是入口设置和业务选择权威。平台配置和凭据引用仅在辅控/集控选定后读取。部署健康中的入口进程就绪不代表工程发布、节点首值或设备运行就绪。旧普通 ZIP 维护恢复和 systemd 路径不接受新实例。

新安装示例：

```sh
python3 packaging/product/deploy.py install --package /绝对路径/产品包.tar.gz \
  --scenario unconfigured --mode user \
  --prefix /绝对路径/程序目录 --config-dir /绝对路径/配置目录 --data-dir /绝对路径/数据目录
python3 packaging/product/deploy.py start --prefix /绝对路径/程序目录
```

首次设置入口为 `http://127.0.0.1:8000/`。不要求 MySQL 服务、客户端、账号或迁移已准备。选择采集转发后直接使用本机配置；选择辅控/集控后，已有本机 MySQL、平台账号/迁移、凭据及节点配置须可核验，否则保持选择并显示失败，修正后显式重试。
