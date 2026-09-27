# 通信输入公共约束 v1

`@powercomm/communication-inputs/v1` 是无框架、无网络、无权限状态的输入校验包。
SCADA 的 Qt Resource 将同一份 `browser.js` 放在现有脚本之前；Forward 的 React
客户端以 npm 本地版本化依赖导入 `index.mjs`。不复制源文件到另一个仓库。

`fields.schema.json` 登记相同约束，Node 测试核对边界和类型。当前只有端口、公共地址、
IOA。SCADA 与 Forward 的公共地址上限分别保留为 65535 和 65534，不能因字段同名
抹平现有服务端语义。该包不替代服务端校验、授权或运行模型预检。

破坏性校验变更升级包主版本与导入路径；发布同时锁定该包版本、摘要及 SCADA 仓库
修订。后续共享字段在有两个实际消费者时逐步加入，不把整套权限、工程或 UI 状态放入公共包。
