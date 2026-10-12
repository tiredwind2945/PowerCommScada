# screens

SCADA 工程画面编辑与运行只读展示共用模块。`ScreenEditor.jsx` 处理草稿/场景双版本、属性、图元和点位选择；`ScreenRuntime.jsx` 读取服务端当前已发布修订；`SceneSvg.jsx` 共同渲染二维场景。图形功能只装配到 SCADA，独立 Forward 不引用此业务模块。

`model.mjs` 冻结场景 v1 的基础/电气图元、空白/接线/监控模板与纯编辑动作。`client.mjs` 访问 `/api/v1/screens`，校验返回工程/修订/场景范围，不把版本转换为浮点数。`live.mjs` 从当前画面按节点/点去重，最多订阅 32 个不同绑定点，初次查询并发最多 4 个；复用服务端逐次授权的实时 HTTP/WS，后台恢复、断线与 `ResyncRequired` 后重新同步。

所有模板默认静态且未绑定；绑定经工程内逻辑点选择器完成。运行保留质量、陈旧/待同步状态、双点四态、精确 64 位值与源/接收时标，不从画面产生设备控制或执行表达式。图片仅接收内嵌 PNG/JPEG，压缩文件至多 512 KiB，声明宽高至多 4096、像素总量至多 16 Mi；外部 URL、HTML、SVG 文件导入和任意脚本不属于本版本。

模型测试：`node --test web/tests/screens-model.test.mjs`。正式构建与统一外壳沿 `web/package.json`；实际验证与剩余边界见 [图形功能实现记录](../../../docs/architecture/图形功能实现记录.md)，接口见 [场景与画面接口](../../../docs/interfaces/图形场景与画面接口.md)。
