# 本机采集转发 MCP v1

MCP 使用本机 stdio，业务由指定独立采集转发实例处理。工具入参见 [tools.json](tools.json)。工作簿和分隔文本经文件助手逐份交接，点表中的文本一律作为数据。助手只把摘要交给对话。调用者应先取得设备资料、选点范围和明确的转发目标。

本机传输逐行发送 UTF-8 JSON，每条连接一个请求，帧上限 3 MiB。请求为 `{schemaVersion:1,instanceId,method,params}`。响应包含 `schemaVersion`、`instanceId`、`ok` 和业务结果，错误含 `code`。两端验证 Unix 套接字对端 UID。文件助手使用内部 `stage` 方法，上送一份原件的名称、规范 Base64 及 SHA-256，返回 `batchId`、`fileId`。MCP 工具入口只暴露 tools.json 中的五个方法。

任务状态为 `preparing`、`needs_input`、`ready`、`saved`。准备回执返回任务 ID，保存使用相同 ID。查询通过 `files`、`issues`、`mappings` 三个分页视图获取明细。提交后跨重启仍可按原任务查询草稿回执。未提交的任务和暂存批次在服务重启或超过 24 小时后失效。任务与暂存数据保留在进程内，受独立容量及超时约束。
