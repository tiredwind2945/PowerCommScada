# 辅控 PDF 轮廓与本地文字识别

PDF 导入沿用显式 `pdfImport` 配置，仅 Linux 隔离工作进程支持；默认关闭。此次功能不自动改写运行实例配置。依赖见同目录 `pdf-ocr-requirements.txt`。安装目标为专用 Python 环境，不能使用工程或设备服务的全局 Python。RapidOCR 1.4.4 的识别模型随包安装，worker 无网络，不在运行时下载模型。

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

隔离边界保持：无网络、原件临时目录、只读运行时、3GiB 地址空间、180秒CPU/单文档墙钟上限、8MiB输出、64文件句柄、同进程最多一个解析任务。BLAS/OpenMP/ONNX 线程限制为1，避免多CPU机器在初始化阶段耗尽地址空间。工程请求仍有240秒总截止时间。OCR未安装时建筑轮廓仍可生成，界面报告转曲文字未识别；OCR损坏或解析超时返回错误，不静默使用不完整候选。

软件及模型许可需随实际发行包保留：PyMuPDF 依其项目许可；RapidOCR包内 LICENSE、模型许可分别随环境归档。上游说明：[RapidOCR](https://pypi.org/project/rapidocr-onnxruntime/)、[模型许可](https://github.com/RapidAI/RapidOCR/blob/main/python/MODEL_LICENSES.md)。本轮仅安装隔离测试环境，未制作或替换现场安装包。
