2026-11-25：普通实例通过 `install/bin/install.py` 安装并确定业务。开发启动器使用 `POWERCOMMSCADA_DEPLOYMENT=/绝对路径/instance/install/deployment.json` 启动该固定实例；默认不再创建网页选业务实例。`--prepare-local` 仅用于显式开发库。

# 本机开发工具

软件交付、安装与启停的唯一入口见 [packaging](../../packaging/README.md)。本目录仅供源码开发，不作为产品安装目录；运行数据继续放在 `data/`，本机配置与凭据继续放在 `config/local/`。

## Linux 开发启动

先完成统一构建。首次使用空的本机开发目标时，显式准备数据库，再启动：

```sh
./tools/dev/start-server.sh --prepare-local
./tools/dev/start-server.sh
```

`--prepare-local` 使用现有本机 MySQL 创建独立的 `powercommscada` 库与 `powercommscada_app` 账号，生成随机数据库口令和固定 pepper，运行仓库迁移器；需要备份时先导出到 `data/local-mysql/backups/`。准备完成后退出，不启动服务。不接管已有用户配置、不删除已有数据库或用户。需要 `sudo -n mysql`、`mysqldump`、CMake、Python、Qt/QMYSQL 和已构建服务。

普通启动只使用已准备配置，不创建账号、不运行迁移。自动管理的开发实例保留原 LAN 预览功能，通过 `socat` 转发到仅监听回环的 SCADA；需要 `ip`、`socat`。`POWERCOMMSCADA_LAN_IP` / `POWERCOMMSCADA_LAN_PORT` 可指定受信任局域网地址与端口，Ctrl+C 停止服务与代理，系统 MySQL 继续运行。`--help` 和 `--version` 不准备配置或数据库。

自有配置通过 `POWERCOMMSCADA_CONFIG` 指定，或使用 `config/local/server.identity.json` 和 `config/local/server.env`；`POWERCOMMSCADA_SERVER_BIN` 可指定构建/安装后的服务可执行文件。发现旧 `install/server.json` 时要求显式选择或迁移到 `config/local`，不静默改用默认配置。已有配置、口令和工程不会因目录整理被重置。

评审服务继续遵守根 AGENTS.md 的 `admin/admin123`、固定业务及保留工程约定；这些底层开发脚本不替代身份维护、节点准备和实际登录核验。

## Windows 开发启动与 QMYSQL

根目录 `start-server.bat` 转调 `tools/dev/start-local-server.ps1`，继续使用已准备的本机数据库配置。`tools/dev/build-qmysql-plugin.ps1` 使用 Qt 源码和 MySQL 客户端开发文件构建匹配插件，默认产物放 `.build/`。目录迁移不构成 Windows 实机验证。

## Forward 底层回归

```sh
./tools/dev/start-forward.sh
```

该入口只用于独立 Forward 管理 API / 协议回归，默认回环端口 8080、数据目录 `data/forward/`，不提供本地管理页面、不准备 SCADA 数据库。可显式传 Forward CLI 参数；`POWERCOMM_FORWARD_BUILD_DIR` / `POWERCOMM_FORWARD_EXECUTABLE` 可选择构建或可执行文件。产品部署使用统一包的 combined/center/node 角色。

本目录同时收纳 `preview_*` 页面夹具和开发评审脚本；它们复用 `web/dev` 与正式组件，不进入生产 Web 模块图或安装包。自动验收编排和浏览器断言分别位于 `tests/acceptance`、`tests/e2e`。
# SQLite 首次业务入口（2026-11-24）

`start-server.sh` 默认启动本机 SQLite 实例，不读取平台配置或数据库凭据。首次运行先显式执行 `tools/dev/start-server.sh --initialize-instance`，随后正常启动并访问 `http://127.0.0.1:8000/`。首次创建拒绝覆盖已有数据。

可用 `POWERCOMMSCADA_INSTANCE_DIR`、`POWERCOMMSCADA_INSTANCE_PORT`、`POWERCOMMSCADA_INSTANCE_ORIGIN` 设置入口；辅控/集控的未来配置引用通过 `POWERCOMMSCADA_INSTANCE_SCADA_CONFIG` 和 `POWERCOMMSCADA_INSTANCE_NODE_CONFIG` 在首次创建时固定。也可直接使用 `packaging/product/instance.py init|run`，其中 `--scada-secrets` 仅在选定平台业务后读取。采集转发不需要这些参数。已有平台使用 `POWERCOMMSCADA_CONFIG` 显式启动，不能用新入口接管旧工程。
