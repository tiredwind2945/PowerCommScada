# PowerCommSCADA

**English** · [简体中文](README.zh-CN.md)

PowerCommSCADA acquires field data over IEC 104 and IEC 61850 MMS, forwards it to upstream systems, and provides operator screens for auxiliary and centralized monitoring. An isolated run verified **200,000 acquisition points and 200,000 forwarding mappings**.

[Watch demos](#product-demos) · [Try the local preview](#preview-and-build) · [Architecture](#architecture) · [Project guide](docs/PROJECT-GUIDE.md)

## Operating modes

| Mode | What it does |
| --- | --- |
| **Standalone acquisition & forwarding** | Import point tables, configure channels and mappings, and inspect live values, quality, channel health, and SOE. [Demo](#standalone-acquisition-and-forwarding-demo) |
| **Substation auxiliary monitoring** | Locate equipment on station and floor views, and review subsystem status, alarms, trends, and reports. [Demo](#substation-auxiliary-monitoring-demo) |
| **Centralized monitoring & control** | Configure multi-station acquisition, build and publish HMI screens and single-line diagrams, and review alarms, trends, and reports. [Demo](#centralized-monitoring-and-control-demo) |

Select the mode at installation. All three share the acquisition and forwarding configuration pages. Standalone uses SQLite and a bounded SOE journal; auxiliary and central share MySQL-backed history, reporting, and authorization.

## Protocols

| Direction | Supported scope |
| --- | --- |
| **Acquisition from devices** | IEC 60870-5-104 and IEC 61850 MMS in all three modes. MMS supports report subscriptions and polling. |
| **Forwarding to upstream systems** | IEC 60870-5-104, including **IEC 61850 MMS → IEC 104**. Standalone forwarding has verified mappings for single- and double-point indications, analog measurements, and integrated totals. Native IEC 61850 forwarding is not implemented. |
| **Additional outputs** | The managed forwarding API also defines read-only Modbus TCP Server and UDP Sender mappings. The EV8000-style auxiliary inspection link has isolated integration evidence; field interoperability is separate. [Forwarding contract](docs/interfaces/中心转发配置接口.md) · [Auxiliary inspection interface](docs/interfaces/辅控单点巡视接口.md) |
| **Controls & setpoints** | Configured IEC 104 single commands and short-float setpoints; direct execution and select-before-operate were tested in isolation. In auxiliary and central modes, control originates from the authenticated application; the upstream plaintext IEC 104 interface remains data-only. [Control boundary and validation](docs/forward/acceptance/managed-iec104-control-ingress.md) |

## Capacity and test evidence

| Scope | Point count | What the number means |
| --- | ---: | --- |
| Standalone acquisition / forwarding | **200,000 points + 200,000 mappings** | Isolated IEC 104 test: 40 × 5,000 input points and one output. An independent receiver verified restart and reconnection. [Restart](docs/verification/独立转发20万点首值恢复-2026-12-17.md) · [Import](docs/verification/多通道20万点表导入与重导-2026-12-17.md) · [Backpressure](docs/verification/独立转发突发过载隔离与保序-2026-12-17.md) |
| Auxiliary / central project setup | **40,000 / 100,000 rows** | Quick-setup point-table budgets. Separate [100,000-point central IEC 104 experiment](docs/verification/集控十万点统一104出口与告警SOE联合故障验证-2026-11-04.md). |
| Auxiliary / central historian | **50,000 selected points per project** | Each point can record multiple samples. Isolated MySQL verification: [Historian tests](docs/verification/辅控集控5万留史点-2026-12-17.md) · [Retention & reports](docs/verification/留史保留和报表联合验证-2026-12-17.md) |
| IEC 104 command configuration | **2,048 command points / 8,192 forwarding mappings per project** | Configuration tier, not simultaneous commands or field authorization. [Capacity tests](docs/verification/控制点2048档容量-2026-12-17.md) |

These are configuration limits or isolated test results, not field acceptance, sustained throughput, or a retention-duration guarantee.

## Product demos

All three are screen recordings from test environments. They loop inline on this page.

### Standalone acquisition and forwarding demo

Map acquisition address **1** to upstream address **101**, apply the configuration, and watch the simulated indication change from **0 to 1**. An independent IEC 104 receiver confirmed the change.

![Standalone acquisition and forwarding screen recording showing point mapping, publication, and a live indication change](docs/demo/forward-preview.webp)

[Full walkthrough and receiver evidence](docs/demo/iec104-loopback.md)

### Substation auxiliary monitoring demo

Start at the station overview, open the **second-floor 2.5D view**, and drill down into environmental monitoring.

![Live auxiliary walkthrough preview: station overview, second-floor 2.5D view, environmental monitoring](docs/demo/auxiliary-preview-full.webp)

[Full 61-second recording (MP4)](https://raw.githubusercontent.com/tiredwind2945/PowerCommScada/main/docs/demo/powercommscada-auxiliary-walkthrough.mp4) · [Chapter guide](docs/demo/README.md)

### Centralized monitoring and control demo

Bind the **101 QF** circuit breaker on a 10 kV single-line diagram, then watch its symbol change from **open to closed** on simulated telemetry. No field commands were issued.

![Centralized monitoring screen recording: single-line editor, breaker binding, and simulated open-to-closed indication](docs/demo/central-preview.webp)

[Screen configuration guide](docs/modules/集控组态与报表.md)

### Screenshots

[Open the full screenshot tour](docs/images/product/GALLERY.md) for point maintenance, forwarding, auxiliary subsystems, central alarms, and reports.

## Architecture

Forward runs field acquisition and upstream forwarding separately from the SCADA Server. Managed deployments use mutual TLS between Forward and SCADA Server. The server owns engineering revisions, authorization and history; React uses HTTP and WebSocket rather than connecting to devices or databases. Published configuration is not treated as active until the target node confirms it.

[![System architecture: shared React Web, local and managed services, and the Forward runtime](docs/images/architecture/architecture.en.webp)](docs/images/architecture/architecture.en.svg)

**Stack:** C++17, Qt 6, [Boost.Asio and Boost.Beast](docs/architecture/ADR-0013-Web网络传输与调度.md), PowerCommFramework, React, MySQL and SQLite.

[Architecture Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [Verification index](docs/verification/README.md) · [Test entry points](tests/README.md)

### Network and communication paths

Standalone uses local Unix-socket IPC. In managed modes, Forward initiates a mutually authenticated TLS session to the center. Browsers use HTTP and WebSocket; TLS-enabled Web deployments use HTTPS and WSS. The upstream plaintext IEC 104 interface in managed modes is data-only.

[Network diagram](docs/images/architecture/network.en.svg)

### How a project goes live

**Import and validate point tables → maintain points and forwarding mappings → publish → verify the active version and live values.** Auxiliary adds equipment matching and PDF floor-plan placement; central adds HMI authoring and single-line diagram publishing.

[Point workflow diagram](docs/images/architecture/point-flow.en.svg)

- **Operate:** live values and quality, channel diagnostics, logs and time-stamped events. Auxiliary and central add alarms, historical trends, and Excel reports.
- **Maintain:** versioned publishing, operation receipts, configuration and instance backups, and in-place Linux updates. Protocol acknowledgments, equipment feedback, and event recovery remain distinct.
- **Start here:** [step-by-step project guide](docs/PROJECT-GUIDE.md) · [module documentation](docs/README.md) · [versioned interfaces](contracts/README.md) · [Linux deployment](packaging/product/ONE-CLICK.md).

## Preview and build

### Preview without devices

To browse the interface, start the standalone development preview. It does not grant device access or control permissions:

```sh
npm --prefix web ci
npm --prefix web run dev:preview
```

### Build from source

The native build requires CMake 3.22+, C++17, Qt 6.10+, Boost 1.83+ headers, ZLIB, OpenSSL 3.x SSL and Crypto, and a matching PowerCommFramework revision. The Web build uses Node.js 20.19+ (20.x) or 22.12+.

Install the Boost headers locally or pass `-DBoost_ROOT=/path/to/boost` to CMake. The build does not download Boost, and deployed services need no separate Boost installation. The default test build also requires Qt Test, HttpServer and WebSockets.

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
```

By default, the build looks for the Framework source in a sibling directory. Set `POWERCOMMFRAMEWORK_SOURCE_DIR` to override it. For native IEC 104 control, `POWERCOMMSCADA_REQUIRE_NATIVE_104_BRIDGE=ON` checks that the SDK exposes the required interfaces. Development build dependencies and the formal delivery lock have separate acceptance criteria. [Dependencies](packaging/dependencies/README.md) · [Installation and maintenance](packaging/product/ONE-CLICK.md)

> The installer is for fresh instances and clears the specified instance directory. For existing instances, follow the backup and in-place update instructions.

---

**Portfolio focus: industrial software, SCADA, edge acquisition, and real-time data systems.** [GitHub profile](https://github.com/tiredwind2945)
