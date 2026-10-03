# @powercomm/point-ui v1

React 19 共享逻辑点列表、详情与编辑器。通过 `/v1` 导入 `PointList`、`PointDetail`、`PointEditor`，通过 `/model` 导入默认值和领域输入校验。

组件接收 `{id, name, type, unit, rowVersion, inputs, historyPolicy}` 视图，输入绑定保留 `{bindingId, channelId, ioa, typeId, enabled}`。`rowVersion` 保持宿主提供的十进制字符串；组件不将它转为数值。完整历史策略在编辑中保留，包括版本、值/质量变化、周期、最长间隔、死区与来源。来源省略时保留契约规定的实时增量语义。

`PointList` 支持 `columns`、`actions` 宿主插槽、`showBindings`、`showHistory`、`typeLabel` 和 `description`，用于展示不同宿主的原始点类型与引用情况。宿主未提供历史策略语义时可隐藏该列。可选 `rowKey(point, index)` 允许本地工程编辑器显示尚未通过校验的重复或非法 ID 行，默认按稳定点 ID 标识记录；这不替代保存时的身份校验。`PointDetail` 接收 `children` 操作插槽。组件不发送 HTTP、不保存凭据、不持有运行状态或正式配置权威。

`PointEditor` 新建时支持单点、双点和模拟量；编辑时稳定 ID 与类型不可改。每点最多 16 项独立输入绑定，显式添加和移除，不截断现有绑定。新建至少一项；编辑可清空。所有已支持 IEC104 TypeId 按领域约束校验，模拟量整数与浮点类型不能混用。禁用绑定仍保留引用。

输入字段复用精确 peer 依赖 `@powercomm/binding-ui` 1.0.0 的 `Iec104BindingFields`；点表宿主将 `bindingId` 映射为字段视图的 `id`，隐藏所属点和固定输入方向，仅将五项输入字段合并回原绑定。其他输入项、点属性和完整历史策略保留。首项 `draft-point-binding/channel/ioa/type-id/enabled` 及多项 `-2` 等字段 ID 保持稳定；TypeId 使用共享的类型下拉列表，点类型相容性继续由点表领域校验和服务端核验。详情表保留点内引用视图，独立跨点绑定列表由各产品宿主使用绑定包装配。

默认输入绑定启用仅表示配置意图，保存不执行采集；宿主仍须分别执行草稿保存、校验、授权发布。`canSave` 和 `busy` 由宿主控制。`showHistory=false` 时仍完整保留宿主历史策略。`prefix` 默认 `draft-point`，首项绑定沿用现有页面字段 ID，多项追加序号。CSS 限定 `pc-point-` 作用域。

模型导出：`pointTypeOptions`、`pointTypeLabel`、`defaultPoint`、`defaultInput`、`defaultHistoryPolicy`、`validatePoint`、`validateInput`、`validateHistoryPolicy`。验证返回空串或可显示的中文错误；不修改输入对象。跨进程授权、引用、并发版本与运行模型验证由服务端完成。
