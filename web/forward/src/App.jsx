import { useState } from "react";
import { ConnectionScreen, ManagementWorkspace } from "./features/management/ManagementWorkspace.jsx";
import {
  ArrowsLeftRight,
  Broadcast,
  CaretRight,
  CheckCircle,
  Clock,
  Cloud,
  Database,
  DesktopTower,
  DownloadSimple,
  FileText,
  Funnel,
  GearSix,
  Globe,
  HardDrives,
  House,
  Leaf,
  Lightning,
  List,
  MagnifyingGlass,
  PaperPlaneTilt,
  PencilSimple,
  Plus,
  Pulse,
  Rows,
  SlidersHorizontal,
  SquaresFour,
  UploadSimple,
  Warning,
  WarningCircle,
  Wrench,
  XCircle,
} from "@phosphor-icons/react";
import {
  acquisitionChannels,
  forwardingChannels,
} from "./data/prototypeData.js";

const navItems = [
  { id: "home", label: "首页", icon: House },
  { id: "points", label: "点表", icon: SquaresFour },
  { id: "acquisition", label: "采集", icon: DesktopTower },
  { id: "forwarding", label: "转发", icon: ArrowsLeftRight },
  { id: "status", label: "状态", icon: Pulse },
  { id: "logs", label: "日志", icon: FileText },
  { id: "settings", label: "设置", icon: GearSix },
];
const channelIconMap = {
  lightning: Lightning,
  "hard-drives": HardDrives,
  leaf: Leaf,
  broadcast: Broadcast,
  cloud: Cloud,
  globe: Globe,
};
const plannedProtocols = new Set(["OPC UA", "MQTT", "HTTP"]);

function downloadText(filename, content) {
  const url = URL.createObjectURL(
    new Blob([content], { type: "text/csv;charset=utf-8" }),
  );
  const anchor = document.createElement("a");
  anchor.href = url;
  anchor.download = filename;
  anchor.click();
  URL.revokeObjectURL(url);
}

function Modal({ title, children, onClose, actions }) {
  return (
    <div
      className="modal-backdrop"
      role="presentation"
      onMouseDown={(event) => event.target === event.currentTarget && onClose()}
    >
      <section
        className="modal-card"
        role="dialog"
        aria-modal="true"
        aria-labelledby="modal-title"
      >
        <div className="panel-heading">
          <h2 id="modal-title">{title}</h2>
          <button
            type="button"
            className="icon-button"
            aria-label="关闭对话框"
            onClick={onClose}
          >
            <XCircle size={21} />
          </button>
        </div>
        <div className="modal-body">{children}</div>
        <div className="modal-actions">{actions}</div>
      </section>
    </div>
  );
}
function Feedback({ children }) {
  return children ? (
    <div className="feedback-banner" role="status" aria-live="polite">
      <CheckCircle size={18} />
      {children}
    </div>
  ) : null;
}
function StatusPill({ status }) {
  const running = status === "running";
  const processing = status === "processing";
  return (
    <span
      className={`status-pill ${running ? "is-running" : processing ? "is-processing" : "is-stopped"}`}
    >
      <span className="status-dot" />
      {running ? "运行中" : processing ? "处理中" : "已停止"}
    </span>
  );
}
function ProtocolTag({ children, accent = "blue" }) {
  return <span className={`protocol-tag protocol-${accent}`}>{children}</span>;
}
function CapabilityTag({ protocol }) {
  return (
    <span
      className={`capability-pill ${plannedProtocols.has(protocol) ? "" : "is-ready"}`}
    >
      {plannedProtocols.has(protocol) ? "规划中" : "首期支持"}
    </span>
  );
}
function Brand({ onClick }) {
  return (
    <button type="button" className="brand brand-button" onClick={onClick}>
      <img className="brand-mark" src="/assets/brand-mark.png" alt="" />
      <div>
        <div className="brand-name">PowerCommManager</div>
        <div className="brand-subtitle">
          Multi-Protocol Data Forwarding for Linux
        </div>
      </div>
    </button>
  );
}
function TopBar({ onNavigate, mode, system, onDisconnect }) {
  return (
    <header className="topbar">
      <Brand onClick={() => onNavigate("home")} />
      <div className="system-meta">
        <span className="demo-badge">{mode === "demo" ? "交互原型 · 演示数据" : "Forwarder 本地管理"}</span>
        <span className={`system-status${mode !== "demo" && !system ? " is-offline" : ""}`}>
          <span className="status-dot" />
          {mode === "demo" ? "演示会话 · 刷新后重置" : system ? "Forwarder 已连接" : "未连接 Forwarder"}
        </span>
        {system && <span>{system.version}</span>}
        {mode && <button className="text-button" onClick={onDisconnect}>{mode === "demo" ? "连接实际服务" : "断开连接"}</button>}
      </div>
    </header>
  );
}
function Sidebar({ active, onNavigate }) {
  return (
    <aside className="sidebar">
      <nav aria-label="主导航">
        {navItems.map(({ id, label, icon: Icon }) => (
          <button
            type="button"
            key={id}
            aria-current={active === id ? "page" : undefined}
            className={`nav-item ${active === id ? "active" : ""}`}
            onClick={() => onNavigate(id)}
          >
            <Icon size={25} />
            <span>{label}</span>
          </button>
        ))}
      </nav>
      <div className="sidebar-footer">
        <div className="footer-copy">
          <strong>稳定连接万物</strong>
          <span>
            CONNECTING A MORE
            <br />
            OPEN WORLD
          </span>
          <i />
        </div>
      </div>
    </aside>
  );
}
function PageHeader({ icon: Icon, title, subtitle, children }) {
  return (
    <div className="page-header">
      <div className="page-heading">
        <div className="page-heading-icon">
          <Icon size={28} weight="duotone" />
        </div>
        <div>
          <h1>{title}</h1>
          <p>{subtitle}</p>
        </div>
      </div>
      <div className="page-actions">{children}</div>
    </div>
  );
}
function StatTile({ icon: Icon, label, value, hint, tone = "blue" }) {
  return (
    <div className={`stat-tile tone-${tone}`}>
      <div className="stat-tile-icon">
        <Icon size={22} weight="duotone" />
      </div>
      <div>
        <span>{label}</span>
        <strong>{value}</strong>
        <small>{hint}</small>
      </div>
    </div>
  );
}
function DetailItem({ label, value }) {
  return (
    <div className="detail-item">
      <span className="detail-label">{label}</span>
      <span className="detail-value">{value}</span>
    </div>
  );
}
function FlowNode({ icon: Icon, title, children, className = "" }) {
  return (
    <div className={`flow-node ${className}`}>
      <Icon size={24} weight="duotone" />
      <strong>{title}</strong>
      <div>{children}</div>
    </div>
  );
}
function channelWithMeta(channel, index) {
  return {
    ...channel,
    id: `${channel.protocol}-${index}`,
    availability: plannedProtocols.has(channel.protocol) ? "planned" : "ready",
  };
}

function ChannelForm({ draft, setDraft, forwarding }) {
  const protocols = forwarding
    ? ["IEC104", "UDP", "MQTT", "HTTP"]
    : ["IEC61850", "IEC104", "Modbus", "OPC UA"];
  return (
    <div className="channel-form">
      <label>
        <span>通道名称</span>
        <input
          autoFocus
          value={draft.name}
          onChange={(event) => setDraft({ ...draft, name: event.target.value })}
        />
      </label>
      <label>
        <span>{forwarding ? "目标协议" : "采集协议"}</span>
        <select
          value={draft.protocol}
          onChange={(event) =>
            setDraft({ ...draft, protocol: event.target.value })
          }
        >
          {protocols.map((item) => (
            <option key={item}>{item}</option>
          ))}
        </select>
      </label>
      <label>
        <span>{forwarding ? "目标地址" : "源地址"}</span>
        <input
          value={draft.endpoint}
          onChange={(event) =>
            setDraft({ ...draft, endpoint: event.target.value })
          }
          placeholder="192.168.1.10:102"
        />
      </label>
      <p>
        <WarningCircle size={16} />
        OPC UA、MQTT、HTTP 为规划能力，原型仅展示配置入口。
      </p>
    </div>
  );
}

function stateField(state, setState, key) {
  return [state[key], (value) => setState((current) => ({
    ...current,
    [key]: typeof value === "function" ? value(current[key]) : value,
  }))];
}

function ChannelPage({ forwarding, state, setState }) {
  const seed = (forwarding ? forwardingChannels : acquisitionChannels).map(
    channelWithMeta,
  );
  const [channels, setChannels] = stateField(state, setState, "channels"),
    [selectedId, setSelectedId] = stateField(state, setState, "selectedId"),
    [search, setSearch] = stateField(state, setState, "search"),
    [modal, setModal] = stateField(state, setState, "modal"),
    [draft, setDraft] = stateField(state, setState, "draft"),
    [feedback, setFeedback] = stateField(state, setState, "feedback");
  const selected =
    channels.find((item) => item.id === selectedId) || channels[0];
  const filtered = channels.filter((channel) =>
    `${channel.name} ${channel.protocol} ${channel.endpoint}`
      .toLowerCase()
      .includes(search.toLowerCase()),
  );
  const openForm = (mode) => {
    setModal(mode);
    setDraft(
      mode === "edit"
        ? {
            name: selected.name,
            protocol: selected.protocol,
            endpoint: selected.endpoint,
          }
        : {
            name: "",
            protocol: forwarding ? "IEC104" : "IEC61850",
            endpoint: "",
          },
    );
  };
  const saveChannel = () => {
    if (!draft.name.trim() || !draft.endpoint.trim()) {
      setFeedback("请填写通道名称和地址");
      return;
    }
    if (modal === "edit") {
      setChannels((items) =>
        items.map((item) =>
          item.id === selected.id ? {
            ...item,
            ...draft,
            detail: { ...item.detail, [forwarding ? "target" : "source"]: draft.endpoint },
          } : item,
        ),
      );
      setFeedback(`已更新“${draft.name}”的原型配置`);
    } else {
      const template = seed[0];
      const created = {
        ...template,
        ...draft,
        id: `custom-${Date.now()}`,
        status: "stopped",
        detail: {
          ...template.detail,
          source: draft.endpoint,
          target: draft.endpoint,
          mapping: "尚未绑定点表",
          points: "0",
          description: "新建的演示通道。",
          note: "新建的演示通道。",
        },
      };
      setChannels((items) => [...items, created]);
      setSelectedId(created.id);
      setFeedback(`已创建“${draft.name}”，当前为未启动的演示配置`);
    }
    setModal(null);
  };
  const toggleChannel = () => {
    const target = selected.status === "running" ? "stopped" : "running";
    setChannels((items) =>
      items.map((item) =>
        item.id === selected.id ? { ...item, status: "processing" } : item,
      ),
    );
    setFeedback(`${target === "running" ? "启动" : "停止"}请求正在处理…`);
    window.setTimeout(() => {
      setChannels((items) =>
        items.map((item) =>
          item.id === selected.id ? { ...item, status: target } : item,
        ),
      );
      setFeedback(
        `“${selected.name}”已${target === "running" ? "启动" : "停止"}（原型反馈）`,
      );
    }, 450);
  };
  const Icon = channelIconMap[selected.icon] || HardDrives;
  const endpoint = selected.endpoint;
  return (
    <div className="workspace">
      <div className="page-title-row">
        <div>
          <h1>{forwarding ? "转发通道管理" : "采集通道管理"}</h1>
          <p>
            {forwarding
              ? "配置数据转发出口，查看映射、状态和失败重试"
              : "配置数据采集入口，查看连接状态和采集质量"}
          </p>
        </div>
        <button
          type="button"
          className="primary-button"
          onClick={() => openForm("new")}
        >
          <Plus size={19} />
          新建{forwarding ? "转发" : "采集"}通道
        </button>
      </div>
      <Feedback>{feedback}</Feedback>
      <div className="content-grid">
        <section className="panel channel-panel">
          <div className="search-row">
            <label className="search-box">
              <MagnifyingGlass size={19} />
              <input
                aria-label="搜索通道"
                value={search}
                onChange={(event) => setSearch(event.target.value)}
                placeholder="搜索名称、协议或地址…"
              />
            </label>
            <button
              type="button"
              className="icon-button"
              aria-label="列表显示方式"
            >
              <List size={20} />
            </button>
          </div>
          <div className="channel-list">
            {filtered.map((channel) => {
              const RowIcon = channelIconMap[channel.icon] || HardDrives;
              return (
                <button
                  type="button"
                  className={`channel-row ${selected.id === channel.id ? "selected" : ""}`}
                  onClick={() => setSelectedId(channel.id)}
                  key={channel.id}
                >
                  <div className={`channel-icon accent-${channel.accent}`}>
                    <RowIcon size={25} weight="duotone" />
                  </div>
                  <div className="channel-copy">
                    <div className="channel-title">
                      {channel.name}
                      <ProtocolTag accent={channel.accent}>
                        {channel.protocol}
                      </ProtocolTag>
                    </div>
                    <div className="channel-endpoint">→ {channel.endpoint}</div>
                  </div>
                  <StatusPill status={channel.status} />
                </button>
              );
            })}
            {filtered.length === 0 && (
              <div className="table-empty">没有匹配的通道</div>
            )}
          </div>
        </section>
        <div className="details-stack">
          <section className="panel detail-panel">
            <div className="panel-heading">
              <h2>通道详细信息</h2>
              <div className="detail-actions">
                <button
                  type="button"
                  className="ghost-button"
                  onClick={() => openForm("edit")}
                >
                  <PencilSimple size={17} />
                  编辑
                </button>
                <button
                  type="button"
                  className={
                    selected.status === "running"
                      ? "danger-button"
                      : "primary-button"
                  }
                  disabled={selected.status === "processing"}
                  onClick={toggleChannel}
                >
                  {selected.status === "running" ? "停止通道" : "启动通道"}
                </button>
              </div>
            </div>
            <div className="detail-grid">
              <div className="detail-column">
                <DetailItem label="通道名称" value={selected.name} />
                <DetailItem
                  label={forwarding ? "目标协议" : "协议类型"}
                  value={
                    <>
                      <ProtocolTag accent={selected.accent}>
                        {selected.protocol}
                      </ProtocolTag>{" "}
                      <CapabilityTag protocol={selected.protocol} />
                    </>
                  }
                />
                <DetailItem
                  label={forwarding ? "目标 IP / 端口" : "源 IP / 端口"}
                  value={endpoint}
                />
                <DetailItem label="绑定点表" value={selected.detail.mapping} />
              </div>
              <div className="detail-column right">
                <DetailItem
                  label="通道状态"
                  value={<StatusPill status={selected.status} />}
                />
                <DetailItem
                  label={forwarding ? "发送点数" : "采集点数"}
                  value={selected.detail.points}
                />
                <DetailItem
                  label={forwarding ? "最近发送" : "最近接收"}
                  value={selected.detail.recent}
                />
                <DetailItem
                  label="说明"
                  value={
                    <div className="note-box">
                      {forwarding
                        ? selected.detail.note
                        : selected.detail.description}
                    </div>
                  }
                />
              </div>
            </div>
          </section>
          <section className="panel flow-panel">
            <div className="panel-heading">
              <h2>数据{forwarding ? "转发" : "采集"}链路</h2>
              <span className="panel-caption">随当前通道更新</span>
            </div>
            <div className="flow-content">
              {forwarding ? (
                <>
                  <FlowNode icon={HardDrives} title="已启用采集通道">
                    IEC61850 · IEC104 · Modbus
                  </FlowNode>
                  <span className="flow-arrow">→</span>
                  <FlowNode icon={Database} title="统一数据层">
                    PointId 标准化
                    <br />
                    品质与时间戳
                  </FlowNode>
                  <span className="flow-arrow">→</span>
                  <FlowNode
                    icon={Icon}
                    title="当前转发通道"
                    className="current"
                  >
                    <ProtocolTag accent={selected.accent}>
                      {selected.protocol}
                    </ProtocolTag>
                    <br />
                    {selected.endpoint}
                  </FlowNode>
                </>
              ) : (
                <>
                  <FlowNode icon={Icon} title="当前数据源">
                    <ProtocolTag accent={selected.accent}>
                      {selected.protocol}
                    </ProtocolTag>
                    <br />
                    {selected.endpoint}
                  </FlowNode>
                  <span className="flow-arrow">→</span>
                  <FlowNode icon={GearSix} title="采集适配器">
                    解析 · 映射 · 品质校验
                  </FlowNode>
                  <span className="flow-arrow">→</span>
                  <FlowNode icon={Database} title="统一数据层">
                    当前值 · SOE · 转发队列
                  </FlowNode>
                </>
              )}
            </div>
          </section>
        </div>
      </div>
      <Metrics forwarding={forwarding} />
      {modal && (
        <Modal
          title={
            modal === "edit"
              ? "编辑通道"
              : `新建${forwarding ? "转发" : "采集"}通道`
          }
          onClose={() => setModal(null)}
          actions={
            <>
              <button
                type="button"
                className="ghost-button"
                onClick={() => setModal(null)}
              >
                取消
              </button>
              <button
                type="button"
                className="primary-button"
                onClick={saveChannel}
              >
                保存配置
              </button>
            </>
          }
        >
          <ChannelForm
            draft={draft}
            setDraft={setDraft}
            forwarding={forwarding}
          />
        </Modal>
      )}
    </div>
  );
}

function MetricCard({ icon: Icon, label, value, unit, tone = "blue" }) {
  return (
    <div className={`metric-card tone-${tone}`}>
      <div className="metric-icon">
        <Icon size={26} weight="duotone" />
      </div>
      <div className="metric-copy">
        <span>{label}</span>
        <strong>{value}</strong>
        <small>{unit}</small>
      </div>
      <div className="sparkline">
        <i />
        <i />
        <i />
        <i />
        <i />
        <i />
      </div>
    </div>
  );
}
function Metrics({ forwarding }) {
  const metrics = forwarding
    ? [
        {
          icon: PaperPlaneTilt,
          label: "当前发送速率",
          value: "1,024",
          unit: "点/秒",
        },
        {
          icon: Database,
          label: "累计发送点数",
          value: "12,486,320",
          unit: "点",
        },
        {
          icon: Warning,
          label: "今日异常",
          value: "3",
          unit: "次",
          tone: "red",
        },
        {
          icon: Clock,
          label: "平均队列延迟",
          value: "18",
          unit: "毫秒",
          tone: "purple",
        },
      ]
    : [
        { icon: Pulse, label: "当前接收速率", value: "1,248", unit: "点/秒" },
        {
          icon: Database,
          label: "累计接收点数",
          value: "28,563,920",
          unit: "点",
        },
        {
          icon: Clock,
          label: "SOE 事件",
          value: "56",
          unit: "次",
          tone: "purple",
        },
        {
          icon: Warning,
          label: "今日异常",
          value: "2",
          unit: "次",
          tone: "red",
        },
      ];
  return (
    <section className="panel metrics-panel">
      <div className="metrics-header">
        <h2>
          {forwarding ? "转发统计" : "采集统计"} <small>演示快照</small>
        </h2>
        <span className="select-button">
          近 1 分钟 <SlidersHorizontal size={16} />
        </span>
      </div>
      <div className="metrics-grid four">
        {metrics.map((metric) => (
          <MetricCard {...metric} key={metric.label} />
        ))}
      </div>
    </section>
  );
}

const pointRows = [
  {
    id: "10001",
    name: "主变_高压侧电流A相",
    type: "遥测",
    data: "FLOAT",
    source: "主变IEC61850",
    target: "CA 1 / IOA 5001",
    quality: "正常",
  },
  {
    id: "10002",
    name: "主变_高压侧电流B相",
    type: "遥测",
    data: "FLOAT",
    source: "主变IEC61850",
    target: "CA 1 / IOA 5002",
    quality: "正常",
  },
  {
    id: "10003",
    name: "主变_断路器位置",
    type: "遥信",
    data: "BOOL",
    source: "主变IEC61850",
    target: "CA 1 / IOA 5101",
    quality: "正常",
  },
  {
    id: "10004",
    name: "站用电_母线电压",
    type: "遥测",
    data: "FLOAT",
    source: "站用电104",
    target: "CA 2 / IOA 6201",
    quality: "正常",
  },
  {
    id: "10005",
    name: "辅控_风机启停",
    type: "遥控",
    data: "BOOL",
    source: "辅控Modbus",
    target: "UDP / 10005",
    quality: "待校验",
  },
  {
    id: "10006",
    name: "环境_室内温度",
    type: "遥测",
    data: "FLOAT",
    source: "环境监测OPC UA",
    target: "MQTT / env.temp",
    quality: "正常",
  },
];

function PointsPage({ state, setState }) {
  const [query, setQuery] = stateField(state, setState, "query"),
    [filter, setFilter] = stateField(state, setState, "filter"),
    [importOpen, setImportOpen] = stateField(state, setState, "importOpen"),
    [fileName, setFileName] = stateField(state, setState, "fileName"),
    [feedback, setFeedback] = stateField(state, setState, "feedback");
  const filters = ["全部", "遥信", "遥测", "遥控"];
  const rows = pointRows.filter(
    (row) =>
      (filter === "全部" || row.type === filter) &&
      `${row.id} ${row.name} ${row.source} ${row.target}`
        .toLowerCase()
        .includes(query.toLowerCase()),
  );
  const exportRows = () => {
    downloadText(
      "powercomm-points-demo.csv",
      [
        "PointId,点位名称,点类型,源通道,目标地址,品质",
        ...pointRows.map((row) =>
          [
            row.id,
            row.name,
            row.type,
            row.source,
            row.target,
            row.quality,
          ].join(","),
        ),
      ].join("\n"),
    );
    setFeedback("已生成 CSV 导出文件");
  };
  const importRows = () => {
    setImportOpen(false);
    setFeedback(
      `已校验并载入 ${fileName || "mapping_demo.csv"}：1,280 条记录，104 条待补充目标地址（原型数据）`,
    );
  };
  return (
    <div className="utility-page">
      <PageHeader
        icon={SquaresFour}
        title="点表管理"
        subtitle="维护源点、内部 PointId 与目标协议地址映射"
      >
        <button type="button" className="ghost-button" onClick={exportRows}>
          <DownloadSimple size={17} />
          导出 CSV
        </button>
        <button
          type="button"
          className="primary-button"
          onClick={() => setImportOpen(true)}
        >
          <UploadSimple size={18} />
          导入点表
        </button>
      </PageHeader>
      <Feedback>{feedback}</Feedback>
      <div className="stat-grid four">
        <StatTile icon={Rows} label="点表总数" value="1,280" hint="演示数据" />
        <StatTile
          icon={CheckCircle}
          label="映射正常"
          value="1,176"
          hint="91.9%"
          tone="green"
        />
        <StatTile
          icon={WarningCircle}
          label="待校验"
          value="104"
          hint="需要关注"
          tone="orange"
        />
        <StatTile
          icon={Clock}
          label="当前版本"
          value="v24"
          hint="草稿"
          tone="purple"
        />
      </div>
      <div className="utility-grid point-layout">
        <section className="panel table-panel">
          <div className="table-toolbar">
            <div>
              <h2>
                <span className="heading-mark" />
                点位映射清单
              </h2>
              <p>支持 CSV / Excel / JSON 的导入映射流程</p>
            </div>
            <label className="search-box compact">
              <MagnifyingGlass size={18} />
              <input
                aria-label="搜索点位"
                value={query}
                onChange={(event) => setQuery(event.target.value)}
                placeholder="搜索点位名称、PointId…"
              />
            </label>
          </div>
          <div className="filter-tabs">
            {filters.map((item) => (
              <button
                type="button"
                key={item}
                aria-pressed={filter === item}
                className={filter === item ? "active" : ""}
                onClick={() => setFilter(item)}
              >
                {item}
                <span>
                  {
                    pointRows.filter(
                      (row) => item === "全部" || row.type === item,
                    ).length
                  }
                </span>
              </button>
            ))}
          </div>
          <div className="data-table-scroll">
            <table className="semantic-table">
              <thead>
                <tr>
                  <th>PointId</th>
                  <th>点位名称</th>
                  <th>点类型</th>
                  <th>源采集通道</th>
                  <th>目标地址</th>
                  <th>品质</th>
                </tr>
              </thead>
              <tbody>
                {rows.map((row) => (
                  <tr key={row.id}>
                    <td className="mono">{row.id}</td>
                    <td>
                      <strong>{row.name}</strong>
                    </td>
                    <td>
                      {row.type}
                      <small>{row.data}</small>
                    </td>
                    <td>{row.source}</td>
                    <td className="mono target-address">{row.target}</td>
                    <td
                      className={
                        row.quality === "正常" ? "quality-ok" : "quality-warn"
                      }
                    >
                      {row.quality}
                    </td>
                  </tr>
                ))}
              </tbody>
            </table>
            {rows.length === 0 && (
              <div className="table-empty">没有匹配的点位</div>
            )}
          </div>
        </section>
        <aside className="panel mapping-panel">
          <div className="panel-heading">
            <h2>
              <span className="heading-mark" />
              映射检查
            </h2>
            <Funnel size={18} />
          </div>
          <div className="mapping-score">
            <div className="score-ring">
              <strong>91.9%</strong>
              <span>通过率</span>
            </div>
            <div>
              <strong>1,176 / 1,280</strong>
              <p>点位映射检查通过</p>
            </div>
          </div>
          <div className="check-list">
            <div>
              <CheckCircle size={18} />
              <span>源点地址完整</span>
              <strong>1,280</strong>
            </div>
            <div>
              <CheckCircle size={18} />
              <span>目标地址有效</span>
              <strong>1,176</strong>
            </div>
            <div className="warning">
              <WarningCircle size={18} />
              <span>待补充目标地址</span>
              <strong>104</strong>
            </div>
          </div>
          <button
            type="button"
            className="wide-button"
            onClick={() =>
              setFeedback("全量检查完成：1,176 条通过，104 条需要补充目标地址")
            }
          >
            开始全量检查 <CaretRight size={16} />
          </button>
        </aside>
      </div>
      {importOpen && (
        <Modal
          title="导入点表"
          onClose={() => setImportOpen(false)}
          actions={
            <>
              <button
                type="button"
                className="ghost-button"
                onClick={() => setImportOpen(false)}
              >
                取消
              </button>
              <button
                type="button"
                className="primary-button"
                onClick={importRows}
              >
                校验并导入
              </button>
            </>
          }
        >
          <div className="import-flow">
            <label className="file-drop">
              <UploadSimple size={28} />
              <strong>选择 CSV、Excel 或 JSON 文件</strong>
              <span>{fileName || "也可以直接使用内置演示文件"}</span>
              <input
                type="file"
                accept=".csv,.xlsx,.json"
                onChange={(event) =>
                  setFileName(event.target.files?.[0]?.name || "")
                }
              />
            </label>
            <div className="import-preview">
              <strong>映射预检</strong>
              <span>PointId → 内部唯一标识</span>
              <span>source → 采集通道与源地址</span>
              <span>target → 转发协议地址</span>
            </div>
          </div>
        </Modal>
      )}
    </div>
  );
}

const healthRows = [
  {
    name: "采集适配层",
    sub: "4 个通道 / 3 个运行中",
    value: 86,
    icon: DesktopTower,
    tone: "blue",
  },
  {
    name: "统一数据层",
    sub: "映射、缓存、当前值与 SOE",
    value: 98,
    icon: Database,
    tone: "green",
  },
  {
    name: "转发适配层",
    sub: "4 个通道 / 3 个运行中",
    value: 79,
    icon: ArrowsLeftRight,
    tone: "purple",
  },
];
function StatusPage({ onNavigate, state, setState }) {
  const [windowSize, setWindowSize] = stateField(state, setState, "windowSize"),
    [onlyIssues, setOnlyIssues] = stateField(state, setState, "onlyIssues");
  return (
    <div className="utility-page">
      <PageHeader
        icon={Pulse}
        title="实时状态"
        subtitle="查看采集、统一数据层与转发链路健康度"
      >
        <label className="select-control">
          <Clock size={17} />
          <select
            aria-label="统计时间范围"
            value={windowSize}
            onChange={(event) => setWindowSize(event.target.value)}
          >
            <option>近 1 分钟</option>
            <option>近 15 分钟</option>
            <option>近 1 小时</option>
          </select>
        </label>
        <button
          type="button"
          aria-pressed={onlyIssues}
          className={onlyIssues ? "primary-button" : "ghost-button"}
          onClick={() => setOnlyIssues((value) => !value)}
        >
          <Funnel size={18} />
          {onlyIssues ? "仅看异常" : "筛选异常"}
        </button>
      </PageHeader>
      <div className="stat-grid five">
        <StatTile icon={Pulse} label="接收速率" value="1,248" hint="点 / 秒" />
        <StatTile
          icon={Database}
          label="累计接收"
          value="28.56M"
          hint={windowSize}
          tone="green"
        />
        <StatTile
          icon={PaperPlaneTilt}
          label="转发速率"
          value="1,024"
          hint="点 / 秒"
          tone="purple"
        />
        <StatTile
          icon={ArrowsLeftRight}
          label="累计转发"
          value="12.49M"
          hint={windowSize}
        />
        <StatTile
          icon={WarningCircle}
          label="未处理异常"
          value="3"
          hint="需要关注"
          tone="red"
        />
      </div>
      <div className="status-layout">
        <section className="panel health-panel">
          <div className="panel-heading">
            <h2>
              <span className="heading-mark" />
              链路健康度
            </h2>
            <span className="live-label">
              <span className="status-dot" />
              演示快照
            </span>
          </div>
          <div className="health-list">
            {healthRows
              .filter((row) => !onlyIssues || row.value < 90)
              .map((row) => {
                const Icon = row.icon;
                return (
                  <div className="health-row" key={row.name}>
                    <div className={`health-icon tone-${row.tone}`}>
                      <Icon size={23} weight="duotone" />
                    </div>
                    <div className="health-copy">
                      <strong>{row.name}</strong>
                      <span>{row.sub}</span>
                    </div>
                    <div className="health-progress">
                      <div>
                        <span style={{ width: `${row.value}%` }} />
                      </div>
                      <small>{row.value}%</small>
                    </div>
                    <StatusPill status="running" />
                  </div>
                );
              })}
          </div>
          <div className="system-health">
            <div>
              <strong>服务整体健康度</strong>
              <span>通道在线率 40% · 数据时效 30% · 错误率 30%</span>
            </div>
            <strong className="health-number">
              92<small>/ 100</small>
            </strong>
          </div>
        </section>
        <aside className="panel incident-panel">
          <div className="panel-heading">
            <h2>
              <span className="heading-mark" />
              最近异常
            </h2>
            <button
              type="button"
              className="text-button"
              onClick={() => onNavigate("logs", { level: "告警" })}
            >
              查看全部
            </button>
          </div>
          <div className="incident-list">
            <div>
              <WarningCircle size={19} />
              <span>
                <strong>MQTT到平台</strong>
                <small>连接超时，正在重试</small>
              </span>
              <time>14:18</time>
            </div>
            <div>
              <WarningCircle size={19} />
              <span>
                <strong>辅控Modbus</strong>
                <small>通道已停止</small>
              </span>
              <time>14:02</time>
            </div>
            <div className="resolved">
              <CheckCircle size={19} />
              <span>
                <strong>站用电104</strong>
                <small>断线后已自动恢复</small>
              </span>
              <time>13:48</time>
            </div>
          </div>
          <button
            type="button"
            className="wide-button"
            onClick={() => onNavigate("logs", { level: "告警" })}
          >
            打开异常日志 <ArrowsLeftRight size={16} />
          </button>
        </aside>
      </div>
    </div>
  );
}

const logRows = [
  {
    time: "2025-04-24 14:26:17",
    level: "信息",
    source: "IEC61850",
    message: "主变IEC61850 采集周期完成，接收 1,248 个点位",
  },
  {
    time: "2025-04-24 14:25:31",
    level: "信息",
    source: "IEC104",
    message: "104到巡视系统 转发完成，发送 1,024 个点位",
  },
  {
    time: "2025-04-24 14:24:18",
    level: "告警",
    source: "Modbus",
    message: "辅控Modbus 连接超时，正在进行第 3 次重试",
  },
  {
    time: "2025-04-24 14:23:03",
    level: "信息",
    source: "DataCore",
    message: "点表映射检查完成，发现 104 个待校验点位",
  },
  {
    time: "2025-04-24 14:21:56",
    level: "信息",
    source: "System",
    message: "成功导入点表 mapping_20250424.csv（1,280 条）",
  },
  {
    time: "2025-04-24 14:20:11",
    level: "错误",
    source: "MQTT",
    message: "MQTT到平台 发布失败，Broker 返回连接拒绝",
  },
];
function LogsPage({ state, setState }) {
  const [query, setQuery] = stateField(state, setState, "query"),
    [level, setLevel] = stateField(state, setState, "level"),
    [source, setSource] = stateField(state, setState, "source"),
    [advanced, setAdvanced] = stateField(state, setState, "advanced"),
    [paused, setPaused] = stateField(state, setState, "paused"),
    [feedback, setFeedback] = stateField(state, setState, "feedback");
  const visible = logRows.filter(
    (row) =>
      (level === "全部" || row.level === level) &&
      (source === "全部来源" || row.source === source) &&
      `${row.time} ${row.source} ${row.message}`
        .toLowerCase()
        .includes(query.toLowerCase()),
  );
  const exportLogs = () => {
    downloadText(
      "powercomm-logs-demo.csv",
      [
        "时间,级别,来源,消息",
        ...visible.map((row) =>
          [row.time, row.level, row.source, row.message].join(","),
        ),
      ].join("\n"),
    );
    setFeedback(`已导出当前筛选结果，共 ${visible.length} 条`);
  };
  return (
    <div className="utility-page">
      <PageHeader
        icon={FileText}
        title="运行日志"
        subtitle="查询服务、通道、点表和运行事件"
      >
        <button type="button" className="ghost-button" onClick={exportLogs}>
          <DownloadSimple size={17} />
          导出当前结果
        </button>
        <button
          type="button"
          className={paused ? "primary-button" : "ghost-button"}
          onClick={() => {
            setPaused((value) => !value);
            setFeedback(
              paused ? "已恢复实时日志流（原型）" : "已暂停实时日志流",
            );
          }}
        >
          {paused ? "恢复实时" : "暂停实时"}
        </button>
      </PageHeader>
      <Feedback>{feedback}</Feedback>
      <section className="panel log-panel">
        <div className="log-toolbar">
          <label className="search-box">
            <MagnifyingGlass size={18} />
            <input
              aria-label="搜索日志"
              value={query}
              onChange={(event) => setQuery(event.target.value)}
              placeholder="搜索时间、来源或消息…"
            />
          </label>
          <div className="filter-tabs compact-tabs">
            {["全部", "信息", "告警", "错误"].map((item) => (
              <button
                type="button"
                key={item}
                aria-pressed={level === item}
                className={level === item ? "active" : ""}
                onClick={() => setLevel(item)}
              >
                {item}
              </button>
            ))}
          </div>
          <button
            type="button"
            className="ghost-button"
            aria-expanded={advanced}
            onClick={() => setAdvanced((value) => !value)}
          >
            <Funnel size={17} />
            高级筛选
          </button>
        </div>
        {advanced && (
          <div className="advanced-filters">
            <label>
              来源
              <select
                value={source}
                onChange={(event) => setSource(event.target.value)}
              >
                <option>全部来源</option>
                {[...new Set(logRows.map((row) => row.source))].map((item) => (
                  <option key={item}>{item}</option>
                ))}
              </select>
            </label>
            <span>
              当前条件：{level} · {source}
            </span>
            <button
              type="button"
              className="text-button"
              onClick={() => {
                setLevel("全部");
                setSource("全部来源");
                setQuery("");
              }}
            >
              清空筛选
            </button>
          </div>
        )}
        <div className="data-table-scroll">
          <table className="semantic-table log-table">
            <thead>
              <tr>
                <th>时间</th>
                <th>级别</th>
                <th>来源</th>
                <th>消息</th>
              </tr>
            </thead>
            <tbody>
              {visible.map((row) => (
                <tr key={`${row.time}-${row.source}`}>
                  <td className="mono">{row.time}</td>
                  <td>
                    <span className={`log-level level-${row.level}`}>
                      {row.level}
                    </span>
                  </td>
                  <td>{row.source}</td>
                  <td>{row.message}</td>
                </tr>
              ))}
            </tbody>
          </table>
          {visible.length === 0 && (
            <div className="table-empty">没有匹配的日志</div>
          )}
        </div>
        <div className="log-footer">
          <span>
            {paused ? "实时流已暂停" : "实时流已连接"} · 显示 {visible.length}{" "}
            条演示记录
          </span>
          <button
            type="button"
            className="text-button"
            onClick={() =>
              setFeedback(
                "诊断导出任务已创建：将包含筛选日志、状态快照和脱敏配置（原型）",
              )
            }
          >
            <Wrench size={16} />
            创建诊断导出任务
          </button>
        </div>
      </section>
    </div>
  );
}

function HomePage({ onNavigate, acquisition, forwarding }) {
  return (
    <div className="utility-page home-page">
      <PageHeader
        icon={House}
        title="运行总览"
        subtitle="PowerCommForwarder 服务与数据链路概览"
      >
        <span className="header-live">
          <span className="status-dot" />
          服务运行中 · 演示快照
        </span>
      </PageHeader>
      <div className="home-service-banner">
        <div>
          <span className="eyebrow">POWERCOMM FORWARDER</span>
          <h2>多协议数据采集与转发服务</h2>
          <p>采集适配器 → 统一数据层 → 转发适配器</p>
        </div>
        <div className="service-banner-meta">
          <div>
            <span>Linux 服务</span>
            <strong>powercomm-forwarderd</strong>
          </div>
          <div>
            <span>管理接口</span>
            <strong>/api/v1 · WebSocket</strong>
          </div>
          <StatusPill status="running" />
        </div>
      </div>
      <div className="stat-grid four home-stats">
        <StatTile
          icon={DesktopTower}
          label="在线采集通道"
          value="3 / 4"
          hint="75% 在线"
        />
        <StatTile
          icon={ArrowsLeftRight}
          label="在线转发通道"
          value="3 / 4"
          hint="75% 在线"
          tone="purple"
        />
        <StatTile
          icon={Pulse}
          label="当前接收速率"
          value="1,248"
          hint="点 / 秒"
          tone="green"
        />
        <StatTile
          icon={PaperPlaneTilt}
          label="当前转发速率"
          value="1,024"
          hint="点 / 秒"
        />
      </div>
      <div className="home-layout">
        <section className="panel home-health">
          <div className="panel-heading">
            <h2>
              <span className="heading-mark" />
              核心链路健康
            </h2>
            <button
              type="button"
              className="text-button"
              onClick={() => onNavigate("status")}
            >
              查看实时状态 <ArrowsLeftRight size={15} />
            </button>
          </div>
          <div className="home-flow">
            {healthRows.map((row) => {
              const Icon = row.icon;
              return (
                <div className="home-flow-node" key={row.name}>
                  <div className="home-node-icon">
                    <Icon size={24} />
                  </div>
                  <div>
                    <strong>{row.name}</strong>
                    <span>{row.sub}</span>
                  </div>
                  <b className={row.tone}>{row.value}%</b>
                </div>
              );
            })}
          </div>
          <div className="home-health-footer">
            <span>
              <CheckCircle size={18} />
              服务整体健康度
            </span>
            <strong>
              92<small>/ 100</small>
            </strong>
            <em>评分由在线率、数据时效和错误率组成</em>
          </div>
        </section>
        <aside className="panel home-incidents">
          <div className="panel-heading">
            <h2>
              <span className="heading-mark" />
              最近异常
            </h2>
            <button
              type="button"
              className="text-button"
              onClick={() => onNavigate("logs", { level: "告警" })}
            >
              查看日志
            </button>
          </div>
          <div className="home-incident-list">
            <div>
              <WarningCircle size={18} />
              <span>
                <strong>MQTT到平台</strong>
                <small>连接超时，正在重试</small>
              </span>
              <time>14:18</time>
            </div>
            <div>
              <WarningCircle size={18} />
              <span>
                <strong>辅控Modbus</strong>
                <small>通道已停止</small>
              </span>
              <time>14:02</time>
            </div>
          </div>
          <button
            type="button"
            className="wide-button"
            onClick={() => onNavigate("logs", { level: "告警" })}
          >
            打开异常日志 <ArrowsLeftRight size={16} />
          </button>
        </aside>
      </div>
      <div className="home-bottom">
        <section className="panel home-channel-card">
          <div className="panel-heading">
            <h2>
              <span className="heading-mark" />
              采集通道
            </h2>
            <button
              type="button"
              className="text-button"
              onClick={() => onNavigate("acquisition")}
            >
              管理通道
            </button>
          </div>
          <div className="home-channel-list">
            {acquisition.slice(0, 3).map((channel) => (
              <div className="home-channel-row" key={channel.name}>
                <span>{channel.name}</span>
                <ProtocolTag accent={channel.accent}>
                  {channel.protocol}
                </ProtocolTag>
                <StatusPill status={channel.status} />
              </div>
            ))}
          </div>
        </section>
        <section className="panel home-channel-card">
          <div className="panel-heading">
            <h2>
              <span className="heading-mark" />
              转发通道
            </h2>
            <button
              type="button"
              className="text-button"
              onClick={() => onNavigate("forwarding")}
            >
              管理通道
            </button>
          </div>
          <div className="home-channel-list">
            {forwarding.slice(0, 3).map((channel) => (
              <div className="home-channel-row" key={channel.name}>
                <span>{channel.name}</span>
                <ProtocolTag accent={channel.accent}>
                  {channel.protocol}
                </ProtocolTag>
                <StatusPill status={channel.status} />
              </div>
            ))}
          </div>
        </section>
      </div>
    </div>
  );
}

const initialSettings = {
  autoStart: true,
  autoRestart: true,
  hotReload: true,
  reportRecovery: true,
  persistence: true,
  watchdog: true,
  logLevel: "info",
  retention: "7",
};
function SettingToggle({ label, description, checked, onChange }) {
  return (
    <button
      type="button"
      className={`setting-toggle-row ${checked ? "is-on" : ""}`}
      aria-pressed={checked}
      onClick={() => onChange(!checked)}
    >
      <span className="setting-toggle-copy">
        <strong>{label}</strong>
        <small>{description}</small>
      </span>
      <span className="setting-switch" aria-hidden="true">
        <i />
      </span>
    </button>
  );
}
function SettingsPage({ state, setState }) {
  const [section, setSection] = stateField(state, setState, "section"),
    [settings, setSettings] = stateField(state, setState, "settings"),
    [saved, setSaved] = stateField(state, setState, "saved"),
    [runtime, setRuntime] = stateField(state, setState, "runtime"),
    [versions, setVersions] = stateField(state, setState, "versions"),
    [confirmOpen, setConfirmOpen] = stateField(state, setState, "confirmOpen"),
    [applying, setApplying] = stateField(state, setState, "applying"),
    [feedback, setFeedback] = stateField(state, setState, "feedback");
  const dirtyCount = Object.keys(settings).filter(
      (key) => settings[key] !== saved[key],
    ).length,
    pendingCount = Object.keys(saved).filter(
      (key) => saved[key] !== runtime[key],
    ).length;
  const update = (key, value) => {
    setSettings((current) => ({ ...current, [key]: value }));
    setFeedback("");
  };
  const saveDraft = () => {
    if (!dirtyCount) return;
    const nextVersion = versions.runtime + 1;
    setSaved(settings);
    setVersions((current) => ({ ...current, draft: nextVersion }));
    setFeedback(`草稿 v${nextVersion} 已保存，${dirtyCount} 项变更等待应用`);
  };
  const apply = () => {
    setConfirmOpen(false);
    setApplying(true);
    setFeedback("正在校验配置并提交到 Forwarder…");
    window.setTimeout(() => {
      setRuntime(saved);
      setVersions((current) => ({
        runtime: current.draft,
        draft: current.draft,
      }));
      setApplying(false);
      setFeedback(
        `Forwarder 已确认配置 v${versions.draft}，运行状态与草稿一致`,
      );
    }, 650);
  };
  const reset = () => {
      setSettings(saved);
      setFeedback("已撤销未保存的修改");
    },
    rollback = () => {
      setSettings(runtime);
      setSaved(runtime);
      setVersions((current) => ({ ...current, draft: current.runtime }));
      setFeedback(`已回退到当前运行配置 v${versions.runtime}`);
    };
  const sections = [
    { id: "service", label: "服务运行参数", icon: GearSix },
    { id: "policy", label: "运行策略", icon: SlidersHorizontal },
    { id: "storage", label: "日志与存储", icon: Database },
    { id: "diagnostic", label: "诊断与维护", icon: Wrench },
  ];
  return (
    <div className="utility-page settings-page">
      <PageHeader
        icon={GearSix}
        title="系统设置"
        subtitle="维护服务策略；保存草稿后需确认应用"
      >
        <button
          type="button"
          className="ghost-button"
          disabled={!dirtyCount}
          onClick={reset}
        >
          <XCircle size={17} />
          撤销修改
        </button>
        <button
          type="button"
          className="ghost-button"
          disabled={!pendingCount || applying}
          onClick={() => setConfirmOpen(true)}
        >
          <CheckCircle size={17} />
          应用到 Forwarder
        </button>
        <button
          type="button"
          className="primary-button"
          disabled={!dirtyCount}
          onClick={saveDraft}
        >
          <CheckCircle size={18} />
          保存草稿
        </button>
      </PageHeader>
      <Feedback>{feedback}</Feedback>
      <div className="settings-layout">
        <aside className="panel settings-nav-panel">
          <div className="settings-nav-heading">
            <span className="heading-mark" />
            <div>
              <strong>设置目录</strong>
              <small>PowerCommForwarder</small>
            </div>
          </div>
          <nav className="settings-nav-list">
            {sections.map((item) => {
              const Icon = item.icon;
              return (
                <button
                  type="button"
                  key={item.id}
                  aria-current={section === item.id ? "page" : undefined}
                  className={section === item.id ? "active" : ""}
                  onClick={() => setSection(item.id)}
                >
                  <Icon size={19} weight="duotone" />
                  <span>
                    <strong>{item.label}</strong>
                    <small>
                      {item.id === "service"
                        ? "进程与接口"
                        : item.id === "policy"
                          ? "恢复与热加载"
                          : item.id === "storage"
                            ? "轮转与留存"
                            : "状态与操作记录"}
                    </small>
                  </span>
                  <CaretRight size={14} />
                </button>
              );
            })}
          </nav>
        </aside>
        <main className="settings-content">
          <section className="settings-service-banner">
            <div className="settings-service-icon">
              <GearSix size={27} weight="duotone" />
            </div>
            <div>
              <span className="eyebrow">CONFIGURATION CENTER</span>
              <h2>Forwarder 运行配置</h2>
              <p>Manager 只维护配置和控制流程，通信会话由独立后台服务负责。</p>
            </div>
            <div className="settings-service-meta">
              <StatusPill status={applying ? "processing" : "running"} />
              <span>
                {dirtyCount
                  ? `${dirtyCount} 项未保存`
                  : pendingCount
                    ? `${pendingCount} 项待应用`
                    : "运行配置已同步"}
              </span>
            </div>
          </section>
          <div className="settings-grid settings-main-grid">
            {section === "service" && (
              <>
                <section className="panel settings-card settings-card-wide">
                  <div className="panel-heading">
                    <h2>
                      <span className="heading-mark" />
                      服务基本信息
                    </h2>
                    <span className="settings-readonly">只读</span>
                  </div>
                  <div className="settings-form-grid">
                    <label className="setting-field">
                      <span>systemd 服务</span>
                      <input value="powercomm-forwarderd" readOnly />
                    </label>
                    <label className="setting-field">
                      <span>配置文件</span>
                      <input
                        value="/opt/powercomm/config/system.json"
                        readOnly
                      />
                    </label>
                    <label className="setting-field">
                      <span>REST 接口</span>
                      <input value="/api/v1" readOnly />
                    </label>
                    <label className="setting-field">
                      <span>事件通道</span>
                      <input value="/api/v1/events · WebSocket" readOnly />
                    </label>
                  </div>
                </section>
                <section className="panel settings-card">
                  <div className="panel-heading">
                    <h2>
                      <span className="heading-mark" />
                      服务生命周期
                    </h2>
                  </div>
                  <div className="settings-toggle-list">
                    <SettingToggle
                      label="开机自动启动"
                      description="由 systemd 管理服务生命周期"
                      checked={settings.autoStart}
                      onChange={(value) => update("autoStart", value)}
                    />
                    <SettingToggle
                      label="异常自动拉起"
                      description="进程异常退出后自动恢复"
                      checked={settings.autoRestart}
                      onChange={(value) => update("autoRestart", value)}
                    />
                  </div>
                </section>
                <section className="panel settings-card settings-card-accent">
                  <div className="panel-heading">
                    <h2>
                      <span className="heading-mark" />
                      配置生命周期
                    </h2>
                  </div>
                  <div className="settings-summary-list">
                    <div>
                      <span>当前运行版本</span>
                      <strong>v{versions.runtime}</strong>
                    </div>
                    <div>
                      <span>已保存草稿</span>
                      <strong>
                        {pendingCount ? `v${versions.draft} · 待应用` : "与运行一致"}
                      </strong>
                    </div>
                    <div>
                      <span>未保存修改</span>
                      <strong>{dirtyCount} 项</strong>
                    </div>
                  </div>
                  <button
                    type="button"
                    className="wide-button"
                    disabled={!pendingCount}
                    onClick={rollback}
                  >
                    回退到运行配置
                  </button>
                </section>
              </>
            )}
            {section === "policy" && (
              <section className="panel settings-card settings-card-wide">
                <div className="panel-heading">
                  <h2>
                    <span className="heading-mark" />
                    数据可靠性策略
                  </h2>
                  <span className="settings-readonly">保存后应用</span>
                </div>
                <div className="settings-toggle-list settings-toggle-grid">
                  <SettingToggle
                    label="Report 恢复订阅"
                    description="断线恢复后重新建立报告订阅"
                    checked={settings.reportRecovery}
                    onChange={(value) => update("reportRecovery", value)}
                  />
                  <SettingToggle
                    label="配置热加载"
                    description="配置变更后进入待确认状态"
                    checked={settings.hotReload}
                    onChange={(value) => update("hotReload", value)}
                  />
                  <SettingToggle
                    label="Watchdog 监护"
                    description="持续检查进程和通道心跳"
                    checked={settings.watchdog}
                    onChange={(value) => update("watchdog", value)}
                  />
                  <SettingToggle
                    label="持久化当前值与 SOE"
                    description="服务重启后恢复最近状态"
                    checked={settings.persistence}
                    onChange={(value) => update("persistence", value)}
                  />
                </div>
              </section>
            )}
            {section === "storage" && (
              <section className="panel settings-card settings-card-wide">
                <div className="panel-heading">
                  <h2>
                    <span className="heading-mark" />
                    日志轮转策略
                  </h2>
                  <span className="settings-readonly">保存后应用</span>
                </div>
                <div className="settings-form-grid">
                  <label className="setting-field">
                    <span>日志级别</span>
                    <select
                      value={settings.logLevel}
                      onChange={(event) =>
                        update("logLevel", event.target.value)
                      }
                    >
                      <option value="info">信息（INFO）</option>
                      <option value="warning">告警（WARNING）</option>
                      <option value="error">错误（ERROR）</option>
                    </select>
                  </label>
                  <label className="setting-field">
                    <span>保留文件数</span>
                    <select
                      value={settings.retention}
                      onChange={(event) =>
                        update("retention", event.target.value)
                      }
                    >
                      <option value="3">3 个</option>
                      <option value="7">7 个</option>
                      <option value="14">14 个</option>
                    </select>
                  </label>
                  <label className="setting-field">
                    <span>日志目录</span>
                    <input value="/opt/powercomm/logs/" readOnly />
                  </label>
                </div>
                <button
                  type="button"
                  className="wide-button"
                  onClick={() =>
                    setFeedback(
                      "日志导出任务已创建（原型），不会尝试打开服务器文件系统",
                    )
                  }
                >
                  创建日志导出任务
                </button>
              </section>
            )}
            {section === "diagnostic" && (
              <section className="panel settings-card settings-card-wide">
                <div className="panel-heading">
                  <h2>
                    <span className="heading-mark" />
                    诊断与维护
                  </h2>
                  <span className="settings-readonly">只读操作</span>
                </div>
                <div className="diagnostic-actions">
                  {["生成诊断包", "查看服务时间线", "校验数据目录"].map(
                    (label) => (
                      <button
                        type="button"
                        className="diagnostic-action"
                        key={label}
                        onClick={() =>
                          setFeedback(`${label}任务已创建（原型）`)
                        }
                      >
                        <span>
                          <Wrench size={20} />
                          <strong>{label}</strong>
                          <small>生成可追踪的后台任务与结果</small>
                        </span>
                        <CaretRight size={16} />
                      </button>
                    ),
                  )}
                </div>
              </section>
            )}
          </div>
        </main>
      </div>
      {confirmOpen && (
        <Modal
          title="确认应用配置"
          onClose={() => setConfirmOpen(false)}
          actions={
            <>
              <button
                type="button"
                className="ghost-button"
                onClick={() => setConfirmOpen(false)}
              >
                取消
              </button>
              <button type="button" className="primary-button" onClick={apply}>
                确认应用 {pendingCount} 项变更
              </button>
            </>
          }
        >
          <div className="confirm-copy">
            <WarningCircle size={28} />
            <div>
              <strong>将草稿 v{versions.draft} 应用到 Forwarder</strong>
              <p>
                服务会先校验配置；失败时继续使用当前运行版本
                v{versions.runtime}，并保留变更记录。
              </p>
            </div>
          </div>
        </Modal>
      )}
    </div>
  );
}

function createDemoChannelState(channels, forwarding) {
  const seeded = channels.map(channelWithMeta);
  return {
    channels: seeded, selectedId: seeded[0].id, search: "", modal: null,
    draft: { name: "", protocol: forwarding ? "IEC104" : "IEC61850", endpoint: "" },
    feedback: "",
  };
}

function createDemoState() {
  return {
    acquisition: createDemoChannelState(acquisitionChannels, false),
    forwarding: createDemoChannelState(forwardingChannels, true),
    points: { query: "", filter: "全部", importOpen: false, fileName: "", feedback: "" },
    status: { windowSize: "近 1 分钟", onlyIssues: false },
    logs: { query: "", level: "全部", source: "全部来源", advanced: false, paused: false, feedback: "" },
    settings: {
      section: "service", settings: initialSettings, saved: initialSettings, runtime: initialSettings,
      versions: { runtime: 24, draft: 24 }, confirmOpen: false, applying: false, feedback: "",
    },
  };
}

export function App() {
  const [active, setActive] = useState("home");
  const [mode, setMode] = useState(() => new URLSearchParams(window.location.search).get("mode") === "demo" ? "demo" : null);
  const [serviceToken, setServiceToken] = useState("");
  const [serviceSystem, setServiceSystem] = useState(null);
  const disconnect = () => { setMode(null); setServiceToken(""); setServiceSystem(null); };
  // Demo state lives only for this browser session and never represents Forwarder state.
  const [demoState, setDemoState] = useState(createDemoState);
  const pageState = (page) => ({
    state: demoState[page],
    setState: (next) => setDemoState((current) => ({
      ...current,
      [page]: typeof next === "function" ? next(current[page]) : next,
    })),
  });
  const navigate = (page, context = {}) => {
    if (page === "logs" && context.level) {
      setDemoState((current) => ({
        ...current,
        logs: { ...current.logs, level: context.level, query: "", source: "全部来源", advanced: true },
      }));
    }
    setActive(page);
  };
  let view;
  if (mode === null) view = <ConnectionScreen onConnect={(token) => { setServiceToken(token); setMode("service"); setActive("home"); }} onDemo={() => { setMode("demo"); setActive("home"); }} />;
  else if (mode === "service") view = <ManagementWorkspace active={active} token={serviceToken} onNavigate={navigate} onSystem={setServiceSystem} onDisconnect={disconnect} />;
  else if (active === "home") view = <HomePage onNavigate={navigate} acquisition={demoState.acquisition.channels} forwarding={demoState.forwarding.channels} />;
  else if (active === "acquisition" || active === "forwarding")
    view = <ChannelPage key={active} forwarding={active === "forwarding"} {...pageState(active)} />;
  else if (active === "points") view = <PointsPage {...pageState("points")} />;
  else if (active === "status") view = <StatusPage onNavigate={navigate} {...pageState("status")} />;
  else if (active === "logs") view = <LogsPage {...pageState("logs")} />;
  else view = <SettingsPage {...pageState("settings")} />;
  return (
    <div className="app-shell">
      <TopBar onNavigate={navigate} mode={mode} system={serviceSystem} onDisconnect={disconnect} />
      <Sidebar active={active} onNavigate={navigate} />
      <main className="main-content">{view}</main>
    </div>
  );
}
