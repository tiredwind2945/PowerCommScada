# 工程领域

公开接口和 `powercommscada_project` 构建目标保持稳定，`src` 实现按用途分组：

| 子目录 | 内容 |
| --- | --- |
| `catalog` | 工程、点位、通道、转发、计算等配置模型与校验 |
| `engineering` | 工程配置、点表输入、名称识别及状态语义 |
| `publication` | 发布任务、批次及版本协调 |
| `package` | 工程包 codec、参与器、捕获及通用快照 |
| `recovery` | 恢复方案、隔离、安装与恢复专用包处理 |

共享点名识别词库唯一来源为 `contracts/point-recognition/v1/rules.json`，由 CMake 生成原生输入，Web 直接读取相同文件，使用跨端一致性测试核验。目录调整不改变工程包 schema、迁移版本或发布门禁。
