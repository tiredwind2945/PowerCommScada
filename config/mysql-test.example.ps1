# 复制到 config/local/mysql-test.ps1 后填写；config/local 已被 .gitignore 排除。
# 只用于隔离测试库。不要填写生产账号，不要把实际口令提交到仓库或聊天消息。

$env:POWERCOMMSCADA_TEST_MYSQL_HOST = '127.0.0.1'
$env:POWERCOMMSCADA_TEST_MYSQL_PORT = '3306'
$env:POWERCOMMSCADA_TEST_MYSQL_DATABASE = 'powercommscada_test'
$env:POWERCOMMSCADA_TEST_MYSQL_USERNAME = 'powercommscada_test'
$env:POWERCOMMSCADA_TEST_MYSQL_PASSWORD = '<replace-in-local-copy>'

# 迁移测试会在上述专用测试库创建版本/审计表。确认该库可写且不是生产库后才改为 1。
$env:POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION = '0'
