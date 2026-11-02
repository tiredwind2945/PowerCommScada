# 首次选择业务的部署记录 v3

v3 只表示新建 combined 部署的初始业务尚未配置（`scenario=unconfigured`）；安装组件与 v2 combined 相同。v2 的固定场景及其启动配置不变，v2 不接受 `unconfigured`。不自动迁移已有记录，也不将 v3 用作升级或转换场景。

记录中的 scenario 是**安装时初始模式**，不是当前业务状态；实际首次选择及其版本、授权与审计以单独的 `businessSelection` 持久状态为准，安装记录不会在选择后改写。底层 CLI 不允许直接安装 v3，只有一键编排使用内部显式参数时才可安装；v3 安装不写入 `businessPresentation`，但单纯安装并不授予首次选择权限：部署编排方须在启动前配置实例 ID、私有状态与受限授权，遵循 [业务选择契约](../../web-host/v1/business-selection.md)。未完成初始化或授权时不能宣称首次选择可用。节点尚未发布，也不自动采集。
