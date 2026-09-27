# Linux 本地启动

在仓库根目录执行：

```bash
./install/start-server.sh
```

默认登录地址为 `http://127.0.0.1:8000/login`，按 `Ctrl+C` 优雅停止。脚本优先使用 `install/server.json`、其次使用被 Git 忽略的 `config/local/server.identity.json`，最后使用 `config/server.identity.example.json`。可通过 `POWERCOMMSCADA_CONFIG` 指定其他配置，通过 `POWERCOMMSCADA_SERVER_BIN` 指定可执行文件；配置中显式设置的端口优先于默认值。

首次运行前需有已构建的服务端、可用的 MySQL 数据库与 QMYSQL 驱动。当前仓库没有本机数据库口令；脚本会在缺少密钥时停止，并列出缺少的变量。不要把真实口令提交到仓库或发送到聊天中。

使用身份示例配置时，在被 Git 忽略的 `config/local/server.env` 中设置：

```bash
POWERCOMMSCADA_MYSQL_PASSWORD='已有 powercommscada_app 账号的口令'
POWERCOMMSCADA_IDENTITY_PEPPER_V1='首次部署生成并保持不变的随机密钥'
```

把示例文字替换为本机真实口令和密钥，创建后运行 `chmod 600 config/local/server.env`。pepper 可用 `openssl rand -hex 32` 生成；已有用户时必须继续使用创建这些用户时的原 pepper，否则其密码校验将失败。数据库名、账号或端口不同则复制 `config/server.identity.example.json` 到 `config/local/server.identity.json` 并按实际环境修改。正式部署应配置独立 HTTPS 入口及密钥。
