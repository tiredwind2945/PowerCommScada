# 辅控 PDF 轮廓与本地文字识别

2026-11-28 起，普通 Linux 辅控安装默认准备并启用 PDF 导入，覆盖此前“默认关闭、人工安装”的部署约定。采集转发和集控不自动启用；通用手工配置示例仍须显式提供有效环境路径。依赖输入见 `pdf-ocr-requirements.txt`，完整版本锁为 `pdf-ocr.lock.txt`。解析使用实例私有 Python 环境，不修改宿主全局 Python。RapidOCR 1.4.4 模型随离线 wheels 交付，隔离 worker 无网络，不在运行时下载模型。

完整开发包构建将匹配构建机 Python 小版本及架构的 wheels、依赖锁和逐文件 SHA256 放在 `share/powercomm/pdf/`，解析脚本位于 `share/powercommscada/import/`。构建可通过 `POWERCOMM_PDF_WHEELHOUSE` 复用离线 wheels；未指定时仅在构建阶段用 pip 下载锁定版本，没有 pip 时可用 uv 创建私有构建工具环境。安装器仅从包内 wheels 安装；需匹配包内 Python/架构，有 venv、bubblewrap 和可用的用户命名空间。PDF/OCR 实际隔离自检失败会在删除旧实例前阻断。

安装后环境位于 `config/scada/pdf-runtime-<依赖摘要>/`，配置自动指向本实例环境及交付脚本。已有实例可经同包的 `pdf_runtime.configure(record, release)` 显式补齐；该调用只改 PDF 配置，既有工程与绑定保持。程序启动不自动联网安装依赖。

Ubuntu AppArmor 用户命名空间限制启用时，需加载 PDF 安装器提供的 bubblewrap 专用策略；仅开发工具或桌面应用内自检通过不能证明正式用户服务可用。默认用户服务安装会从 systemd 用户管理器再次执行完整隔离自检，失败保留旧实例。

示例（安装路径按目标主机设置）：

```sh
python3 -m venv /opt/powercomm-pdf
/opt/powercomm-pdf/bin/python -m pip install -r packaging/dependencies/pdf-ocr-requirements.txt
```

`pdfImport` 配置项为：

```json
{
  "pdfImport": {
    "enabled": true,
    "pythonEnvironmentPath": "/opt/powercomm-pdf",
    "workerPath": "/opt/powercommscada/pdf_structure_worker.py",
    "bubblewrapPath": "/usr/bin/bwrap"
  }
}
```

worker 文件使用仓库 `server/integration/cad/pdf_structure_worker.py` 的当前版本。宿主必须支持非特权用户命名空间。虚拟环境的 Python 链接及 `pyvenv.cfg` 的 home 必须指向真实解释器目录；解释器位于 `/usr` 外时只暴露其规范发行目录，不能通过用户家目录别名间接访问。

验证使用 `powercommscada_integration_pdf_reader`，显式设置 `POWERCOMMSCADA_TEST_PDF_ENV` 与 `POWERCOMMSCADA_TEST_BWRAP`。另设 `POWERCOMMSCADA_TEST_REAL_PDF` 可测试育仁变地面层图纸的真实轮廓、旋转、OCR 和 TT09 识别。该可选样本断言专用于此测试资料，通用解析不依赖文件名。

每份 PDF 在无网络的独立进程中解析，使用原件临时目录和只读运行时。每个进程限制为 3 GiB 地址空间、180 秒 CPU 和墙钟时间、8 MiB 输出和 64 个文件句柄。服务同时最多解析三份，按原件顺序返回结果。BLAS、OpenMP、ONNX 和 OpenCV 每进程各用一个线程，避免多核主机上的线程栈与内存分配区耗尽地址空间。工程请求总截止时间为 240 秒。OCR 未安装时仍可生成轮廓，界面提示转曲文字未识别。OCR 损坏或解析超时会返回错误。

预览和生成共用按原件 SHA-256 索引的内存缓存。缓存只保存通过校验的解析结果，最多记账 64 MiB、64 份，单份最多保留 7 分钟。命中缓存后仍执行请求授权、草稿版本和计划签名校验。

软件及模型许可需随实际发行包保留：PyMuPDF 依其项目许可；RapidOCR包内 LICENSE、模型许可分别随环境归档。上游说明：[RapidOCR](https://pypi.org/project/rapidocr-onnxruntime/)、[模型许可](https://github.com/RapidAI/RapidOCR/blob/main/python/MODEL_LICENSES.md)。本轮仅安装隔离测试环境，未制作或替换现场安装包。
