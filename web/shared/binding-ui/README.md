# @powercomm/binding-ui v1

React 19 共享协议地址绑定列表和 IEC104 字段片段，不包含表单、保存按钮、HTTP、会话、配置生命周期或协议实现。通过 `/v1` 导入 `BindingList`、`Iec104BindingFields`，通过 `/model` 导入地址验证和 TypeId 元数据。

视图为 `{id, pointId, channelId, direction: 'input' | 'output', enabled, ioa, typeId}`。SCADA 宿主从点位的输入绑定转换该视图，通过现有点位 PUT 保存；Forward 宿主转换 schema 6 的绑定及地址，保留扩展字段和既有工程编辑、保存、校验、应用流程。组件从现有合法字段取值，不复制另一产品源码。

`BindingList` 支持宿主操作和附加列。绑定 ID 不保证跨点唯一，SCADA 须提供 `getRowId(binding)`，如 `pointId + '/' + id`，用于选择与默认行标识；Forward 可沿用绑定 ID。可选 `rowKey(binding,index)` 用于展示尚未通过校验的重复/非法 ID。`addressLabel`、`protocolLabel`、`directionLabel`、`pointName` 和 `channelName` 可由宿主提供；其他协议地址须保留其原始展示，组件不改写它们。

`Iec104BindingFields` 返回字段 `div`，需放在宿主表单中。字段修改回调保持视图其他属性。`showPoint`、`showDirection` 控制字段可见性；`identityReadOnly` 可传布尔值或 `{id, pointId}` 分别约束稳定身份，默认由宿主决定。`directionReadOnly` 控制方向只读。默认不施加 ID 字符正则或长度上限，`maxLength` 可传统一数字或 `{id, pointId, channelId}`；两产品的 ID 合法性分别由各宿主校验。

`referenceFields={point,channel}` 可覆盖默认引用文本框，接受 JSX 或 `render({id,value,onChange,disabled,readOnly,maxLength,label})`，便于宿主保留搜索、datalist 和引用反馈。传 JSX 时宿主须自行落实禁用与只读条件。`prefix` 默认 `draft-binding`，`fieldIds` 可以覆盖 `id`、`point`、`channel`、`direction`、`ioa`、`type-id`、`enabled` 的 DOM ID，保持既有自动化入口。

输入默认支持 16 种已登记 TI，输出仅支持当前服务实现的 TI 1 / 13。`typeIds` 可由宿主缩窄；方向或集合变化不会隐式修改当前 TI，不支持的原值显式显示，待用户修正。模型导出 `IEC104_INPUT_TYPES`、`IEC104_OUTPUT_TYPES`（及 `inputTypeIds` / `outputTypeIds` 别名）、`iec104TypeLabel`、`iec104TypeOptions`、`validateAddress`。验证只检查数值类型、整数边界和宿主允许的 TI 集合，不合并两产品的引用、点类型、禁用通道或授权规则。

CSS 限定 `pc-binding-` 作用域。复选框固定尺寸，移动端不继承宿主输入框全宽。保存草稿不改变现场运行，是否允许引用、执行或发布继续由各宿主和服务端逐次检查。
