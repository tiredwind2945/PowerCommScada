# @powercomm/channel-ui v1

SCADA 与 PowerCommManager 共用的 React 19 通道列表、详情、IEC104 参数和草稿编辑器。
通过 `@powercomm/channel-ui/v1` 导入组件，`/model` 导入默认参数和验证。

组件接收领域视图与回调，不发送 HTTP、不存储令牌、不包含协议栈或运行状态机。
`ChannelList` 支持宿主操作和附加指标列；`ChannelDetail` 支持宿主详情内容。
`Iec104Fields` 支持 client/server，公共地址上限由宿主按后端能力指定。
`ChannelEditor` 只调用宿主保存回调；SCADA 使用版本化 HTTP/CSRF/双版本 CAS，Forward 修改本地工程编辑区后复用既有保存、校验和应用。

配置与状态分列。SCADA 草稿通道不得伪装为已连接；Forward 实际状态取服务快照。
数值边界复用 `@powercomm/communication-inputs/v1`。破坏性 props 变更发布新主版本。
CSS 使用 `pc-channel-` 作用域，不替换两个产品的工作区和认证。

`ChannelEditor` 可选 `compact=true` 将重连、本地地址与时区放入原生 `details`；默认仍完整展开，保持现有 Forward 宿主行为。`Iec104Fields` 的 `basicOnly` / `advancedOnly` 只裁剪显示字段，编辑回调始终在完整 settings 上更新单项，不截断未展开参数。
