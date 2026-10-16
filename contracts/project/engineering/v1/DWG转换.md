# DWG 工程输入与转换 v1

`POST /api/v1/engineering/cad-convert?projectId=...` 接受 JSON `schemaVersion:"1"`、`projectId`、`sourceSha256`、`contentBase64`。输入限 2 MiB，SHA-256 必须与原字节一致；当前识别 AC1015/1018/1021/1024/1027/1032 文件头。文件头识别不构成转换成功。

此动作复用工程导入的同条复合授权（project.read/edit/import/structure.edit、channel.edit、point.read/edit、equipment.read/edit、screen.edit），校验 Origin/CSRF，处理前和返回前重新核验当前会话。无需草稿 ID，无数据库写入或运行激活。只处理请求正文，不接受路径、URL、命令、输出版本或程序参数。

成功响应为 `schemaVersion:"1"`、`projectId`、`sourceSha256`、`format:"dxf"`、`sha256`、`contentBase64`。输出为不超过 8 MiB 的 UTF-8 文本 DXF，前端再次校验摘要并使用既有有界 Worker 校验/解析。原 DWG 以 `format:"dwg"` 保存在原有工程输入实体；底图 sourceSha256 始终引用原 DWG 摘要。转换结果只是临时派生输入，不替代原件，不产生新持久化实体；工程包/备份原样包含原件，克隆沿既有引用重写。

转换通过部署者单独安装的 ODA File Converter 执行，服务不捆绑或自动安装第三方二进制。`cadConversion` 启动配置默认关闭，启用须指定绝对 `converterPath`，Linux 须指定绝对 `bubblewrapPath`，无桌面还须指定绝对 `xvfbRunPath`。固定单文件、无递归、无修复，转换限时 10 秒，同时至多一个；临时目录私有并在返回前清理，日志/错误不向客户端披露工具输出或路径。Linux 同时施加进程 CPU、地址空间和文件大小上限，通过 bubblewrap 隔离 PID/网络和私有目录，仅只读映射系统运行库与私有工作目录；不继承服务机密环境，停止/撤权/超时结束整个进程组。

失败码：503 `CAD_CONVERTER_UNAVAILABLE`（未启用/工具不可用），429 `CAD_CONVERTER_BUSY`，422 `CAD_INPUT_INVALID` / `CAD_CONVERSION_FAILED` / `CAD_OUTPUT_LIMIT`，504 `CAD_CONVERSION_TIMEOUT`；撤权返回 403。原件的单份 2 MiB、全部工程输入 8 MiB，以及场景 2 MiB/合计 16 MiB 预算保持。预览、保存与发布边界保持：转换不生成设备身份、不连接现场，也不自动发布。

ODA 的命令行目录、格式、递归和审计参数以[官方文档](https://www.opendesign.com/guestfiles/oda_file_converter?language=en)为依据。工具安装、服务器使用及再分发许可须由部署者按其许可确认，不因本适配宣称可随产品再分发。仅按实测版本/图元声明支持范围。当前实现 Linux 隔离宿主，Windows/macOS 启用会明确拒绝，待平台原生隔离与部署验证。转换器建议安装在 `/usr`；其他路径当前只映射可执行文件本身，未装配额外依赖目录。

Linux 部署配置示例（路径按单独安装位置填写）：

```json
{
  "cadConversion": {
    "enabled": true,
    "converterPath": "/usr/bin/ODAFileConverter",
    "xvfbRunPath": "/usr/bin/xvfb-run",
    "bubblewrapPath": "/usr/bin/bwrap"
  }
}
```

转换服务需要 bubblewrap 可创建隔离命名空间；不可用时报告失败，不回退到无隔离执行。固定系统只读挂载为 `/usr`、`/bin`、`/lib`、`/lib64`、字体与链接器缓存，工作目录单独可写；不会把工程库、证书、用户目录或环境机密暴露给转换进程。原图中的外部参照文件不会自动补齐，二维提取仍以 Worker 的图层、警告与配额为准。
