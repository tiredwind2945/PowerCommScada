# CAD fixtures

`simple-floor.dxf` 是本项目自建的二维矩形/墙线/文字示例，不含现场图纸。三个 `.dwg` 由本机单独安装的 ODA File Converter 25.12.0.0 从此文件另存为 ACAD2000、2007、2018（AC1015、AC1021、AC1032）。它们是 DWG 真实二进制，不是重命名 DXF；只验证该示例及已有二维实体范围，不构成所有 DWG 文件/版本支持证明。

显式设置 `POWERCOMMSCADA_TEST_ODA_CONVERTER`、`POWERCOMMSCADA_TEST_BWRAP`、可选 `POWERCOMMSCADA_TEST_XVFB_RUN` 后运行 `powercommscada_integration_dwg_conversion`，真实转换用例才执行；未提供依赖时明确跳过。转换器二进制不入库。
