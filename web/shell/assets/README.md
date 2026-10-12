# 入口页静态资源

这些资源由 Qt 内嵌，并通过固定的 `/assets/home/<文件名>` 路由返回；不依赖在线字体或图标 CDN。

- `home-brand.png`：以 `web/forward/public/assets/brand-mark.png` 的既有标识为输入，通过内置 Image Gen 去除深色背景、清理低分辨率边缘并输出透明背景，供浅色外壳使用。原图保留，品牌识别沿用原标识。
- SVG 图标：由已安装的 `@phosphor-icons/react` 2.1.10 的 `regular` 样式直接导出，未手工描绘。对应 `Buildings`、`PresentationChart`、`GearSix`、`Wrench`、`User`、`ArrowRight`、`Info`；箭头分别导出蓝色和白色。许可见 `LICENSE.phosphor.txt`。

品牌图处理提示：保留既有蓝色折纸飞机标识的形状、方向和颜色，去除深蓝矩形背景，输出透明背景、清晰边缘和少量均匀留白；不增加文字、阴影或其他元素。使用内置 Image Gen，未使用 CLI/API 备用流程。
