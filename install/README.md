# Linux 本地启动

在仓库根目录执行：

```bash
./install/start-server.sh
```

首次运行且没有自定义配置时，脚本在**现有本机 MySQL 8** 中创建独立的 `powercommscada` 数据库和 `powercommscada_app` 账号，生成随机数据库口令与长期固定的密码 pepper，并通过仓库迁移器建表。它只连接本机 MySQL，不删除已有数据库或用户。此路径需要本机可执行 `sudo -n mysql`、`mysqldump`、`cmake`、Python 3，以及已配置的 Qt/QMYSQL 构建目录。待迁移时会先把项目库导出到被 Git 忽略的 `data/local-mysql/backups/`。

启动日志会打印两个登录地址：本机 `http://127.0.0.1:8000/login`，其他局域网机器 `http://<本机局域网 IP>:8000/login`。局域网入口由同一脚本启动 HTTP 转发；SCADA 本身继续只监听本机回环地址。空库首次启动创建 Web 用户 `admin`，初始密码 `admin123`；请登录后改密。按 `Ctrl+C` 停止 SCADA 和局域网入口，系统 MySQL 服务继续运行。

其他机器直接打开启动日志中的局域网 HTTP 地址即可，不需要证书。可设置 `POWERCOMMSCADA_LAN_IP` 指定局域网 IP，或设置 `POWERCOMMSCADA_LAN_PORT` 改变默认端口（默认与服务端 HTTP 端口一致）。局域网入口还需要本机安装 `socat` 和 `ip` 命令，并允许客户端连接本机的 HTTP 端口。此入口仅供受信任局域网内预览；需要跨网络部署时应使用 HTTPS。

自动生成的配置与密钥保存在被 Git 忽略的 `config/local/`，再次启动沿用，不会重置已有 Web 账号。

如果已有自己的数据库配置，可使用 `install/server.json`、`config/local/server.identity.json` 或 `POWERCOMMSCADA_CONFIG` 指定；这时脚本不会改动该数据库或口令。可通过 `POWERCOMMSCADA_SERVER_BIN` 指定可执行文件。配置中显式设置的 HTTP 端口优先于默认的 `8000`。

源码构建增加 Node.js/npm 作为 Web 构建工具。CMake 自动使用 `web/package-lock.json` 安装依赖，将共享通道组件构建到 `.build/<preset>/server/app/web/` 并编入服务端；`start-server.sh` 的源码构建路径会自动执行该步骤。安装后的服务端运行不依赖 Node.js。


## 独立转发启动

迁移后的转发版从本仓构建，启动脚本不会创建 SCADA MySQL 库或账号：

```sh
cmake --preset linux-forward -DQt6_ROOT=/path/to/Qt/6.10.0/gcc_64
cmake --build --preset linux-forward --parallel 2
./install/start-forward.sh
```

默认回环管理入口为 `127.0.0.1:8080`，运行数据为忽略目录 `data/forward/`。
管理令牌由原有服务逻辑首次生成，读取该目录的 `management.token` 后连接管理页面。
可直接传原 Forward CLI 参数；`POWERCOMM_FORWARD_BUILD_DIR` 和
`POWERCOMM_FORWARD_EXECUTABLE` 可选择另一统一构建或已安装服务。
生产安装/纳管配置按 [Forward 交付说明](../packaging/forward/README.md)，
迁移不改变配置归属登记和旧数据的显式升级要求。
