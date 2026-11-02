# 点名识别共享规则 v1

`rules.json` 是 Web 与 C++ 名称识别的唯一词库输入。文件保留既有 schemaVersion、ruleVersion 和内容；迁移目录不升级契约。

Web 通过 `web/shared/point-recognition/rules.mjs` 加载，C++ 由 `server/project/CMakeLists.txt` 生成输入。修改规则时运行 `powercommscada_point_name_parity` 跨端一致性测试及相关点表/工程测试，不维护第二份前后端副本。
