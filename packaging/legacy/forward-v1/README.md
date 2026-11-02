# 旧 Forward v1 软件包维护与恢复

2026-11-02：本目录归入旧格式维护区。现行启动器/探针在 `packaging/product/forward`，依赖锁在 `packaging/dependencies`，源码候选在 `packaging/source`；以下历史包内容与验收不代表新包能力。

> 2026-10-23：当前完整产品打包与场景部署入口迁至 [packaging/product](../../product/README.md)，依据 [ADR-0005](../../../docs/architecture/ADR-0005-统一产品构建与场景部署.md)。统一构建始终包含两服务，旧两产品 profile 和预设移除。下文保留 Forward 专项软件包 v1、维护工具与既有验证语境；新统一包采用 `contracts/deployment/v2`，不能用旧文档中的命令和验收结论替代新交付验证。


Forward 交付工具已迁入 PowerCommSCADA 单仓。源码、Web、契约、测试和打包只从本仓读取，
Framework 保持独立链接依赖，不再需要 `powercommforwarder` 检出或第二个产品修订锁。
构建和测试不会注册或启停系统服务。目标设备不需要 Node.js、npm 或 Nginx；部署工具需要
Python 3.10+、systemd 和 `ldd`，服务自身无需 Python。

## 当前构建入口与旧格式边界

当前构建使用 `cmake --preset linux`、`cmake --build --preset linux` 和 `ctest --preset linux`，同时产生两服务。新包通过 `packaging/product/build_linux_package.py` 构建并按场景部署；见[当前说明](../../README.md)。旧产品开关/预设不保留别名。

本目录软件包 v1 的打包器保留原格式与来源门禁，只服务旧包格式维护，不作为当前统一构建的出包入口。下列首次安装、systemd、升级/回滚及验收说明均指旧 Forward v1 包，不能用于新软件包 v2，也不构成本轮统一部署的实现或实机验收。

包包含 `bin/powercomm-forwarderd`、启动包装器、运行探针、`web/` 管理资源、Qt/ZLIB/非 glibc
动态依赖、OpenSSL TLS 后端和运行库、SQLite 驱动及 systemd/环境/部署资产。`manifest.json`
记录统一产品和 Framework 的源码修订/脏状态/差异摘要、原实际构建 profile、兼容结果、主机 ABI
及逐文件 SHA-256。没有 Web `index.html` 则拒绝打包。

打包必须使用本仓配置的构建目录，先增量构建再安装，并核对封包期间源码未变化。
`--framework-dir` 和 `--qt-prefix` 必须与 CMake 配置一致。打包来源门禁要求 Framework 源码检出；
只使用已安装 Framework 包的构建仍可运行，但不具备本工具要求的精确源码交付证据。正式 `--release` 还要求 Release、
重新 `npm ci`/构建 Web、干净产品/Framework 源码、精确 Framework 修订、产品 HEAD 已提交完整
发布输入以及 `releaseBaseline=reviewed`。当前迁移锁为 `development-migration`，正式发布会拒绝；
私有冻结不会将其升级为正式基线。开发包记录实际工作区状态，`releaseEligible=false`。

运行验证在隔离环境变量下解析 ELF 依赖，除 glibc 系列外均须来自包内，并实际装载 Qt OpenSSL
和打开内存 SQLite。目标机须满足包记录的 CPU/glibc ABI；不承诺跨发行版二进制兼容。
SHA-256 检查传输损坏，部署仍须来自受信任渠道。

## 首次安装

包的默认安装结构为 `/opt/powercomm/releases/<packageId>/` 与原子切换的 `/opt/powercomm/current`。可写数据独立保存在 `/var/lib/powercomm/`。安装工具只接管空目录或具有自身标记的目录，拒绝路径穿越、软链接数据目录、未知包文件和内容摘要不符。安装只写版本目录，不启动服务：

```sh
sudo python3 packaging/legacy/forward-v1/deploy.py install --package .build/delivery-artifacts/<package>.tar.gz
```

由运维首次建立 `powercomm` 专用系统用户/组，然后创建数据目录与仅该账户可读写的管理令牌文件，安装并启动服务。以下命令是部署示例，构建和测试不会执行：

```sh
sudo useradd --system --home-dir /var/lib/powercomm --shell /usr/sbin/nologin powercomm
sudo install -d -m 0700 -o powercomm -g powercomm /var/lib/powercomm
sudo sh -c 'umask 077; openssl rand -hex 32 > /var/lib/powercomm/management.token'
sudo chown powercomm:powercomm /var/lib/powercomm/management.token
sudo install -d -m 0755 /etc/powercomm
sudo install -m 0644 /opt/powercomm/current/share/powercomm/packaging/legacy/forward-v1er.env.example /etc/powercomm/forwarder.env
sudo install -m 0644 /opt/powercomm/current/share/powercomm/packaging/powercomm-forwarder.service /etc/systemd/system/powercomm-forwarder.service
sudo systemctl daemon-reload
sudo systemctl enable --now powercomm-forwarder.service
```

首次令牌初始化只执行一次，不能在升级时覆盖。默认管理地址为 `127.0.0.1:8080`；环境文件可以改变地址、端口和本机就绪探针 URL。token 不写入环境变量。对外访问的入口、TLS 和防火墙由部署环境配置。

systemd 使用专用身份、只读系统目录、隔离临时目录、空 capability 集、0700 状态目录、0077 umask 和有界启停时间。`ExecStartPost` 在 15 秒内确认 `/api/v1/health/ready` 返回 200；失败启动由 systemd 处理。SIGTERM 交给服务做受控退出，20 秒后 systemd 才终止。存活检查为 `/api/v1/health/live`；两个健康端点不返回业务数据且无需 token。单元面向当前网络协议配置，串口设备接入需要单独制定设备访问策略。运行期 Watchdog 使用 Type=notify、WatchdogSec=30，心跳必须经过主线程与管理工作线程。NOTIFY_SOCKET 的进程测试验证 READY、暂停时无心跳、恢复心跳和 STOPPING；该通知测试本身不等同真实 systemd；新增实际服务验收见文末。

## 升级、回滚与中断恢复

```sh
sudo python3 packaging/legacy/forward-v1/deploy.py upgrade --package .build/delivery-artifacts/<new-package>.tar.gz --manage-service
sudo python3 packaging/legacy/forward-v1/deploy.py rollback --manage-service
sudo python3 packaging/legacy/forward-v1/deploy.py recover --manage-service
```

升级顺序：验证包与运行依赖 → 暂存版本 → 停服务 → 复制并同步完整数据备份 → 原子切换 `current` → 启动并验证就绪。新服务启动失败或健康检查失败时，恢复旧程序和升级前数据，再确认旧服务就绪。备份失败不会切换版本。备份保存在安装目录的 `backups/<transactionId>/`，仅拥有者可读；备份保留权限与拥有者，并记录逐文件摘要；恢复前校验，损坏备份不会覆盖当前数据。

升级记录先落盘，再执行有状态步骤；操作中断会保留 `pending-upgrade.json`，后续升级必须先 `recover`。恢复失败会保留该记录，可修正外部问题后重试。显式 `rollback` 回到最近一次升级前的数据快照，因此升级后的新配置也会回退；当前数据会重命名为数据目录同级的 `.powercomm-displaced-*`，供检查或人工保留。工具不递归删除用户数据、旧版本、备份或被替换的数据目录。

`--manage-service` 明确允许调用 systemd；未传入时拒绝升级/回滚/恢复。可以使用 `--prefix`、`--data-dir`、`--service` 和 `--ready-url`，但 systemd 的实际路径与 URL 必须同步配置；健康 URL 仅允许本机 HTTP。数据目录与安装目录必须互相独立。不要同时运行其他数据库写入程序；备份边界是已停止的 Forwarder 数据目录。

## 本地验证

`packaging/legacy/forward-v1/tests/` 在临时目录内注入假服务控制器，覆盖完整包安装、资源缺失、篡改、
路径穿越与链接拒绝、升级前备份、启动失败恢复、显式回滚和中断恢复；不会调用 systemd。
来源测试覆盖构建目录、提交输入、Framework 锁、开发候选禁止正式发布，以及两源候选恢复。

```sh
python3 tests/forward/docker_acceptance.py --package <开发包> --build-dir .build/linux --suite iec61850
python3 tests/forward/docker_acceptance.py --package <待验收包> --build-dir .build/linux --duration-seconds 604800 --interval-ms 1000
```

Docker 工具只使用本机已有镜像，网络隔离、非 root、只读根目录、2 CPU/512MiB；仅本机需要时
显式加 `--sudo`。轮数不能当作实际连续时长，只有成功且连续性核验通过、实际达到 604800 秒才
记录 `completed168Hours=true`。短测、SIGKILL 和软件通知不替代物理 IED、整机重启/断电或长稳。
历史已实测范围在迁移后的验收文档中保留；本次迁移须重新构建验证，不能沿用旧包宣称通过。

远程构建验证和正式新包验收仍待完成；门禁拒绝当前开发迁移锁。

## SCADA 纳管服务与真实 systemd 验收

纳管模式使用 `powercomm-forwarder-managed.service`，不能同时启动本地 Web 单元。安装包中包含 `managed.env.example`：将稳定 SCADA 归属 ID `POWERCOMM_SCADA_AUTHORITY_ID`、节点 ID、机器 ID、SCADA 地址/端口/服务端名称写入 `/etc/powercomm/managed.env`，将 CA、客户端证书和私钥分别配置为 `/etc/powercomm/scada-ca.crt`、`scada-client.crt`、`scada-client.key`。私钥由 root 以 0600 保存，经 systemd `LoadCredential` 提供给服务用户；不要把私钥或密码放入环境文件。SCADA 侧必须登记相同机器/节点和证书指纹及工程授权。

首次无快照部署需明确设置 `POWERCOMM_INITIAL_ACTIVATION=--allow-first-activation`；首次发布成功后移除此设置。已有快照可在 SCADA 离线时恢复采集；管理模式与纳管模式的数据目录和配置权威不可混用。沿用本目录的账号、安装和权限步骤，将所选单元安装到 `/etc/systemd/system/` 后 `daemon-reload` 和 `enable --now`；纳管模式不使用 Web HTTP 探针，而以快照恢复成功/首次认证准入的 `READY` 判断进程就绪。

`sudo python3 tests/forward/systemd_acceptance.py --run-systemd --package <包>` 已在本机真实 systemd 实测：隔离账号和服务、启用、崩溃自动恢复、Watchdog、真实 systemctl 升级/回滚及 ExecStart 失败恢复。测试服务随后清理，不留下生产实例。它没有重启宿主机，也不代表跨 schema 数据迁移。记录见 [纳管/systemd 验收](../../../docs/forward/acceptance/managed-systemd.md)。

### 纳管模式升级

纳管服务没有本地 HTTP 管理端。升级、回滚和中断恢复必须指定相同服务与 `--readiness systemd`，部署工具只接受 `Type=notify` 且主进程已收到 READY 的 active/running 状态；不能用 Type=simple 的 active 冒充就绪。

```sh
sudo python3 packaging/legacy/forward-v1/deploy.py upgrade --package <新包> --manage-service --service powercomm-forwarder-managed.service --readiness systemd
sudo python3 packaging/legacy/forward-v1/deploy.py rollback --manage-service --service powercomm-forwarder-managed.service --readiness systemd
sudo python3 packaging/legacy/forward-v1/deploy.py recover --manage-service --service powercomm-forwarder-managed.service --readiness systemd
```

安装路径或数据目录非默认时同步传 `--prefix` / `--data-dir`。升级失败仍恢复旧程序和完整数据，并重新验证 READY。


## 持久配置归属升级

已有数据库或运行快照的旧部署须在停服、完整备份后以服务操作系统账户执行一次显式归属迁移；否则新程序拒绝启动。后续接管/解绑检查预期代次并原子审计，解绑不恢复旧本地运行版本。纳管单元新增必填 `POWERCOMM_SCADA_AUTHORITY_ID`。完整命令、授权责任、旧事件处理和恢复限制见 [配置归属维护](../../../docs/forward/configuration-authority.md)。不要在升级时删除归属文件或自动执行 release；升级工具也不代替这项部署维护决策。


## 开发源码候选

未提交源码可导出产品和 Framework 两份 Git HEAD bundle、当前非忽略源码、逐文件摘要和状态：

```sh
python3 packaging/source/export_source_candidate.py --output .build/delivery-artifacts/source-candidate.tar.gz
python3 packaging/source/freeze_release_candidate.py --output .build/release-candidate/source
```

导出不提交或修改来源；忽略产物、运行数据和 node_modules 不包含在候选中。源软链接、源码
变化或已占用目标会拒绝。归档候选始终 `releaseEligible=false`；重建时校验文件摘要后从
`.source/product.bundle`、`.source/framework.bundle` 恢复对应 HEAD 与索引，保留候选工作树。

私有冻结仅在新隔离目录创建 `codex/` 分支上的候选提交，不提交或推送原仓库。Framework 先
冻结，产品候选锁定该修订与兼容摘要，并设置 `releaseBaseline=development-candidate`。
`release-candidate.json` 保留原 HEAD、源码/索引指纹、精确候选提交、bundle 与锁变化；标记
`candidateOnly=true`、`releaseApproved=false`。它可供开发构建和评审，不通过正式 `--release`。
候选目录为同级 `powercommscada` / `powercommframework`；进入前者后按本文单仓命令重建。
候选不承诺二进制逐字节一致，也不替代人工评审、受信任 CI 或现场验收。
