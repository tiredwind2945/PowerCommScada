# Prototype Instructions

2026-11-27 用户要求将辅控设备配置与设备位置合并，以两个不同页签显示，先提供独立原型评审。沿用现有科技蓝外壳和设备图标；两个页签共用设备选择。仅本地示例交互，不访问正式工程API，不保存发布真实工程。原型总入口“设备配置”，页签“设备配置 / 设备位置”。

Run the local server yourself and open the preview in the browser available to this environment. Do not give the user server-start instructions when you can run it.

Before making substantial visual changes, use the Product Design plugin's `get-context` skill when the visual source is unclear or no longer matches the current goal. When the user gives durable prototype-specific design feedback, preferences, or decisions, record them in `AGENTS.md`.

When implementing from a selected generated mock, treat that image as the source of truth for layout, component anatomy, density, spacing, color, typography, visible content, and hierarchy.

Build app UI in `src/`. Keep `.openai/hosting.json`, `worker/index.js`, `scripts/prepare-sites-build.mjs`, and `tests/sites-worker.test.mjs` intact so the same local prototype can be handed to Sites. Before a Sites handoff, run `npm run build` and `npm run test:sites`; the build must leave `dist/client/index.html`, `dist/server/index.js`, and `dist/.openai/hosting.json`.

2026-11-27 用户要求去掉原型顶部的面包屑、“设备配置”大标题和介绍文字；保留保存操作并收起标题区空白。

2026-11-27 用户要求设备数量/待配置/未定位统计居中放在页签行，保存草稿操作移至同一行右侧。桌面使用左页签、中统计、右保存的单行布局；窄屏统计自然换至第二行。

2026-11-27 用户要求先在现有原型评审 PDF 快速生成：保留设备配置/设备位置双页签；入口放在设备位置页签工具栏，缺底图空态突出入口。选择图纸→示例预览→生成后回到位置精调；区分新增/保留/未匹配，沿用原配色与已有平面和设备SVG。当前仅内存示例与文件元数据，不上传/解析真实PDF，不接正式工程API；原型18126继续保留。
