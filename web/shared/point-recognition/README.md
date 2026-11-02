# 点位名称识别模块

SCADA 产品层的纯函数模块。格式读取继续使用现有点表输入；本模块处理读取后的点名、间隔上下文和工作表名称，不依赖 React、DOM、协议、数据库或实时值。

[共享规则](../../../contracts/point-recognition/v1/rules.json) 集中设备/信号词典、结构编号规则、稳定规则 ID 和版本，`rules.mjs`为Web编译适配；`index.mjs` 提供名称归一、明确主机前缀处理、设备与信号独立匹配、上下文和歧义结果。调用方不再自行维护名称正则。

```js
import {recognizePointName,recognizePointSet} from './index.mjs';
const item=recognizePointName({name:'SF6_110KVGIS室#110KVGIS室风机开关',sheet:'遥控'});
// item.device.id === 'fan'; item.signal.id === 'control'; direction === 'output'
// originalName、prefixes、命中片段、ruleVersion 保留，bindingEligible 始终 false。
```

输入名称及上下文各限512字符；单份报告限2000条，超限明确拒绝。CLI回放按2000条分批。结果深冻结，进程内按原名称/工作表/上下文保存2048项LRU缓存，溢出淘汰最旧项；不缓存实时值或工程授权。

目前接入：

- 辅控通用卡片的静态图示，以及位置标记/房间类型分组。显式工程卡片类别优先；歧义和未识别使用模块图示。
- 工程概况中对已发布逻辑点进行只读识别；现有辅控生成检查与采集配置检查对原始行显示设备、信号建议及依据，25条分页。
- SCADA服务端`PointNameRecognition`在构建时嵌入同一JSON词典，用QtCore执行有界识别。辅控资料导入默认生成设备分组/模块/原名点槽；普通IEC104导入缺少设备编码时按稳定源点编码补全分组。已有编码、类别与生成身份优先保留。
- Framework多站点表的只读回放工具、人工核对回归集及C++/Web全量一致性校验。

`matched` 表示词典对设备和信号各给出一个候选，`partial` 只有一侧被识别，`ambiguous` 有多个同层候选；另有`unmatched/reserved/system/invalid`。上下文层级优先级用于区分主变、开关、刀闸、气室等父子对象，不是统计置信度。单条显式设备名优先于间隔补充；多个相互冲突的末端名称继续报告歧义。

识别结果是核对建议。类型/单位提示不改变源类型、单位或比例，不声明布尔极性、设备启停、报警事实或授权；不生成IOA、不改稳定ID，不创建绑定或控制。服务器计划报告逐行返回`recognition`和`structure.application`（自动生成、沿用、独立点槽、输出或备用资料），通过既有草稿生成事务落库。原表地址与类型明确且通过既有校验的普通导入，仍沿原流程建立输入绑定；名称识别自身不授予绑定资格。已有工程不因规则升级重分组，已发布概况保持只读。完整设备模板、任意厂家点表和自动绑定不因本模块宣称完成。

详细规则与回放证据见[实现验证记录](../../../docs/verification/点位名称识别模块实现与验证-2026-10-17.md)。


运行名称的只读呈现由`presentation.mjs`提供`equipmentNamePresentation(device, rows)`，输出displayName/shortName/context/originalName/source。它复用既有识别与结构建议，将空调附件名称统一为“空调+编号”、SF6末端监测编号与主机位置拆开；只有所有已绑定点名都明确且分组一致时，才为极简旧设备名补充名称上下文。上下文不是设备位置断言，不能写入areaId或坐标。模糊、未知或人工自定义通用名称保留。该适配只用于Web显示，不改变C++生成规则或原始工程名称。
