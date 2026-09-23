# shell

统一 Web 外壳首切片已实现登录、会话恢复、零/单/多工作区选择、退出和自助改密。页面通过 `/api/v1/auth/login|me|logout|password` 使用真实服务端身份，不提供本地伪登录，也不硬编码角色/权限。`/engineering` 已接入按 `project.read` 过滤的工程选择与按 `iam.user.read` 过滤的只读用户目录，分别支持键集翻页和服务端越权反馈；`/ops`、`/diagnostics` 仍为受认证的占位外壳。正式工程组态、用户写入管理、公共导航和任务中心仍待后续业务切片补齐。
