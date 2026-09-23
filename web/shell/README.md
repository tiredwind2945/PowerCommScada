# shell

统一 Web 外壳首切片已实现登录、会话恢复、零/单/多工作区选择、退出和自助改密。页面通过 `/api/v1/auth/login|me|logout|password` 使用真实服务端身份，不提供本地伪登录，也不硬编码角色/权限；`/ops`、`/engineering`、`/diagnostics` 当前仅为受认证的占位外壳。公共导航、任务中心和工程上下文仍待后续业务切片补齐。
