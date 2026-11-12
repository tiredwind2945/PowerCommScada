# Prototype Instructions

Run the local server yourself and open the preview in the browser available to this environment. Do not give the user server-start instructions when you can run it.

Before making substantial visual changes, use the Product Design plugin's `get-context` skill when the visual source is unclear or no longer matches the current goal. When the user gives durable prototype-specific design feedback, preferences, or decisions, record them in `AGENTS.md`.

When implementing from a selected generated mock, treat that image as the source of truth for layout, component anatomy, density, spacing, color, typography, visible content, and hierarchy.

Build app UI in `src/`. Keep `.openai/hosting.json`, `worker/index.js`, `scripts/prepare-sites-build.mjs`, and `tests/sites-worker.test.mjs` intact so the same local prototype can be handed to Sites. Before a Sites handoff, run `npm run build` and `npm run test:sites`; the build must leave `dist/client/index.html`, `dist/server/index.js`, and `dist/.openai/hosting.json`.

2026-11-11：用户评审决定以日常运行任务组织集控导航：运行监控下直接提供实时点位、接线图、历史数据、报表和告警；工程配置保留采集、转发、设备与接线图配置。运行接线图用于查看已发布画面，导入与编辑归工程配置。避免运行监控和实时点表设置重复入口。
2026-11-12：用户希望在保持清晰、简洁的基础上，让集控评审原型的整体样式带一点科技感。使用克制的工业冷蓝与青色，保持点位、告警与接线图的可读性。
2026-11-12：用户纠正视觉方向，不喜欢深蓝色与老式视觉，要求浅蓝色、带一点圆角；此偏好覆盖前述深色导航方案。
2026-11-12：用户希望参考其他科技公司的网页配色。原型采用中性白灰为底、浅蓝用于选中与交互的方向，保留适度圆角。
2026-11-12：用户要求移除各页面内容区顶部重复的“运行监控 / 工程配置 / 系统维护”工作区标题，保留侧栏导航和具体页面标题。
2026-11-12：用户进一步要求去掉内容区左上角与侧栏子节点重复的页面标题；保留供辅助技术读取的标题语义及必要的页面说明、操作入口。
2026-11-12：用户希望各子页面与顶部栏、侧边栏之间的外部空隙更小；统一收紧页面外边距，保留卡片和控件内部的必要间距。
2026-11-12：用户同意将侧栏“运行监控”分组更名为“运行中心”，覆盖此前该分组名称约定；菜单内容不变。
