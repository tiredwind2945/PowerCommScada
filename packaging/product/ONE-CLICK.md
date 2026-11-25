## SQLite 用户模式的默认数据库准备

新 v4 用户模式默认使用 `instanceDatabase: {"mode":"managed-local"}`。安装器只写延后策略；业务未选或选采集转发时不检查 MySQL、不创建数据库目录或凭据。第一次选择辅控/集控后，包内准备器使用本机已安装的 MySQL 程序，在本实例私有目录初始化独立 MySQL、随机生成账号/pepper 并迁移，使用者不需要数据库管理员密码或 defaults 文件。系统 MySQL 程序缺失时提示通过安装器补齐环境。现有共享 MySQL 保持，不尝试认证、重置或接管。

数据库由实例监督，只监听回环地址；切回采集转发会正常停库，平台重启复用原数据和凭据。首次准备失败保留 `data/scada/mysql-control` 的阶段日志，不删除目录或日志强行重试。该路径目前适用于 Linux 非 root 的用户模式；通用系统级托管和 Windows 适配另行实现。下文 `--mysql-defaults` 仅属于显式旧平台/外部数据库部署流程，不是普通用户选择业务的要求。

# Linux 一键部署使用说明

2026-11-24：本文为旧 systemd 平台预初始化流程，须额外显式传入 `--legacy-platform-initialize` 才可执行。新的首次选择使用 `deploy.py install --scenario unconfigured --mode user`，见[SQLite 实例流程](../../../contracts/deployment/v4/README.md)；业务未选时无 MySQL 前置条件，采集转发全程不使用 MySQL。新的 SQLite systemd 托管尚未实现，不把本页旧流程作为其替代。

本流程面向**新建、空白的 combined 评审实例**：同机安装 SCADA 平台、纳管 Forward 和独立 HTTPS 入口。部署后由管理员首次登录选择业务；部署不会填写采集或转发地址、导入点表，也不会发布工程。

这是一条正在验证的原生 Linux 部署路径，并非正式发布或现场验收结论。当前目标麒麟机所用的 Python 3.8、旧 Docker 容器环境尚不受本流程支持；不要直接用此流程覆盖那台机器已有的部署。升级、回滚、接管已有数据库或节点、跨机安装和自动恢复均不支持。

## 准备条件

- 目标机为运行 systemd 的 Linux，CPU 架构与产品包一致，使用 Python **3.10 或更高版本**。目标机还须安装可执行的 `openssl`、MySQL 客户端 `mysql`、支持 TLS 的 `nginx` 和 `systemctl`；以 IP 指定访问地址时还需要支持 `ip -j address show` 的 iproute2。目标环境必须能运行包内 Qt 和系统库；架构相同不能单独证明 ABI 兼容。
- 本机已有可用的 **MySQL 8** 服务，并提供其绝对路径 Unix socket。安装器只通过本机 socket 管理固定库 `powercommscada` 和专用账号 `powercommscada_app`，迁移器通过 `127.0.0.1` 和指定 MySQL 端口连接同一个实例。固定库及所有同名账号均不得已存在。MySQL 管理连接须能直接证明全局 `ALL PRIVILEGES ... WITH GRANT OPTION`，间接角色授权和权限不足不视为已通过；请先由数据库管理员确认该服务器可用于创建新库及专用账号。
- 命令必须由 root 执行；工具不会自动提权、安装系统软件、配置防火墙或信任证书。MySQL 管理身份可由当前 root 的 socket 认证提供；如使用客户端配置文件，使用 `--mysql-defaults /绝对路径` 指定仅所有者可读写的普通文件。不要将数据库密码放入命令行。安装器将随机密码经标准输入交给 MySQL 客户端执行账号创建；MySQL 服务端的通用日志、审计插件或其他诊断机制可能记录账号创建 SQL，是否脱敏取决于服务器配置。不能据此承诺数据库端日志不含明文；安装前应由数据库管理员确认日志策略和访问控制。
- 默认安装目录 `/opt/powercomm`、配置目录 `/etc/powercomm` 和数据目录 `/var/lib/powercomm` 均必须不存在，且互不包含。systemd 隔离禁止将它们放在 `/home`、`/root`、`/tmp`、`/var/tmp` 或 `/run/user` 下；安装包本身可以放在 Downloads。已有目标目录、服务单元、固定库或账号会被拒绝，不能通过指向旧数据绕过。
- TCP 端口 `8000`（平台本机回环）、`9443`（本机纳管入口）和 HTTPS 端口默认 `8443` 需要可用。安装器检查后不会预留端口。局域网访问还要求网络路由和防火墙允许所选 HTTPS 端口，需由环境管理员事先安排。
- 从可信渠道获取适用于目标机的 `.pyz` 单文件交付包，按交付渠道提供的摘要或签名验证来源。包内摘要只检查内容一致性，不能单独证明发布者身份。开发包不是正式发布包，安装时必须显式传入 `--allow-development-package`。

## 预检与安装

下面示例使用 IP `192.0.2.10`、MySQL 默认端口和评审自签名证书。请将地址、socket 和包路径换成目标机实际值；示例 IP 必须已经配置在目标机处于启用状态的网卡上。如果使用 DNS 名称，部署工具不会解析或验证其外部可达性，须由管理员确认 DNS 与网络。不要包含 URL 协议或端口到 `--access-host` 中。

先运行检查：

```sh
sudo python3 /path/to/powercommscada-installer.pyz \
  --check \
  --access-host 192.0.2.10 \
  --mysql-socket /run/mysqld/mysqld.sock \
  --review-account \
  --self-signed-review \
  --allow-development-package
```

`--check` 不创建安装目录、数据库或服务；它会解包和校验可信软件包并运行包内运行环境探针，也会以所提供的管理身份只读检查 MySQL 权限及固定目标。检查结果中的警告和不确定项需要单独处理；该快照不预留目录和端口，也不保证随后安装成功。

确认预检通过后，使用相同参数去掉 `--check`，执行一次安装：

```sh
sudo python3 /path/to/powercommscada-installer.pyz \
  --access-host 192.0.2.10 \
  --mysql-socket /run/mysqld/mysqld.sock \
  --review-account \
  --self-signed-review \
  --allow-development-package
```

如果实际 MySQL 端口不是 3306，增加 `--mysql-port 端口`；如果 HTTPS 端口不是 8443，增加 `--https-port 端口`（范围 1024～65535）。若改用已有证书，删除 `--self-signed-review`，同时提供 `--certificate /绝对路径/证书.pem --private-key /绝对路径/私钥.pem`。证书 SAN 必须匹配访问地址，剩余有效期至少 7 天，私钥须与证书匹配且仅所有者可访问。自签名评审证书有效期为 365 天；续期未自动化。

可用 `--prefix`、`--config-dir`、`--data-dir` 指定满足上述隔离规则的新绝对路径；路径及其中的任何现有父级均不得是符号链接。单文件包已内置对应产品归档，不接受额外 `--package` 参数。无需 root 或 MySQL 即可查看内置的使用说明；查看完整参数：

```sh
python3 /path/to/powercommscada-installer.pyz --guide
python3 /path/to/powercommscada-installer.pyz --help
```

## 安装结果和访问

成功结果包含访问 URL、证书路径、SHA-256 指纹、证书到期时间、首次业务选择授权到期时间、服务状态和阶段记录路径。评审账号为 `admin`，密码为 `admin123`，无需首次修改密码。该账号仅按用户已确定的评审约定使用；正式账号策略尚未确定。

首次业务选择授权绑定新实例及实际认证的管理员身份和授权版本，默认有效 24 小时。请在结果所示期限内登录并选择一次业务；选定后由部署业务状态持久保存。若授权过期或身份授权版本改变，不能通过反复运行安装器续期，应保留原实例并走受控身份和实例授权维护流程。

使用自签名证书时，浏览器通常不会默认信任。应通过可信渠道取得结果中列出的证书，核对输出的 SHA-256 指纹，再按访问电脑的证书管理流程安装信任。不要把私钥分发给客户端。使用现有证书时也应由访问电脑信任其签发链。工具不会更改客户端信任或防火墙。

本部署的后端默认按直接 TCP 对端识别登录来源。HTTPS 经本机代理转发后，不同客户端在来源限流维度上会共享代理的本机地址；不会按各自真实 IP 独立限流，也不信任客户端自行伪造的转发头。该共享来源可能让一个客户端的登录失败影响其他客户端；正式环境及多用户场景的可信代理身份与限流策略仍需单独设计和验证。

安装器会尝试通过 HTTPS 校验证书指纹、评审管理员登录、会话和未选择业务的状态。**这不是浏览器验收**：实际浏览器证书信任和登录、WebSocket/WSS、真实 systemd 宿主行为及重启、节点的现场采集转发和业务链路仍需在目标环境分别验证。`processReady` 和节点等待首次激活也不代表工程已经发布或数据链路正常。

## 状态、停机和失败处理

分别查看服务状态与日志：

```sh
sudo systemctl status powercomm-scada.service powercomm-forwarder-managed.service powercomm-scada-https.service
sudo journalctl -u powercomm-scada.service -u powercomm-forwarder-managed.service -u powercomm-scada-https.service --no-pager
```

平台维护需要停机时，可单独停止 `powercomm-scada-https.service` 和 `powercomm-scada.service`；Forward 为独立进程，不应因平台停机被自动停止。只有明确安排采集转发停机时才单独停止 `powercomm-forwarder-managed.service`。停机和重启对现场通信的影响应先由运行人员确认。

默认安装目录下的 `one-click-journal.jsonl` 与 `mysql-preparation.jsonl` 分别记录部署和数据库准备阶段；安装目录建立阶段中断时还可能留下 `pending-install.json`。业务选择目录也包含实例状态与授权记录。若失败发生在平台、Forward 或 HTTPS 代理开始启动之后，部分服务可能仍在运行或已启用；工具保留这些状态，不自动重试、停止或回退。应先查看上述阶段记录及 `systemctl status`、`journalctl`，核对每个服务的实际运行与启用状态，再由运行人员决定后续操作。若安装中断、命令超时或结果未知，**不要重复运行安装，不要删除库、账号、安装目录或日志来强行重试**。保留配置、数据库、身份 pepper、证书私钥、Forward 数据和这些记录，由管理员检查实际服务状态、数据库及原阶段结果，再制定恢复步骤；程序不会自动清理不确定的部分。请勿将受保护的机密文件或完整日志随意传播。

这套入口不提供已有实例的备份、恢复或升级；程序文件回退也不等于数据库回退。安装后应按现场策略保护数据库、配置、身份 pepper、业务选择状态及 Forward 数据，备份可恢复性仍须单独演练。
