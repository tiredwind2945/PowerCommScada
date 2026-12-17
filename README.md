# PowerCommSCADA

**English** · [简体中文](README.zh-CN.md)

**A SCADA platform for power systems, from field data acquisition to operator screens.** Acquire data from field devices, map it to upstream systems, and use the same Web application to configure channels, monitor substations, or build a central-control HMI.

**3 operating modes** · **IEC 104 + IEC 61850 MMS acquisition** · **200,000 points verified in an isolated forwarding test**

Standalone acquisition & forwarding · Substation auxiliary monitoring · Centralized monitoring & control

[Operating modes](#operating-modes) · [Protocols](#protocols) · [Capacity](#capacity-and-test-evidence) · [Screenshots](#screenshots) · [Architecture](#architecture) · [Architecture Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [Project guide](docs/PROJECT-GUIDE.md) · [Build](#preview-and-build)

## Substation auxiliary monitoring demo

Watch the actual auxiliary interface move from the station overview into the second-floor 2.5D view and environmental monitoring. The preview loops below.

![Live auxiliary walkthrough preview: station overview, second-floor 2.5D view, environmental monitoring](docs/demo/auxiliary-preview-full.webp)

[Full 61-second recording (MP4)](https://raw.githubusercontent.com/tiredwind2945/PowerCommScada/main/docs/demo/powercommscada-auxiliary-walkthrough.mp4) · [Chapter guide](docs/demo/README.md)

## Standalone acquisition and forwarding demo

Recorded in an isolated IEC 104 loopback test. Map acquisition address **1** to upstream address **101**, publish the configuration, and watch the simulated indication change from **0 to 1** in the live table. An independent upstream receiver confirmed the same change.

![Standalone acquisition and forwarding screen recording showing point mapping, publication, and a live indication change](docs/demo/forward-preview.webp)

[Full walkthrough and receiver evidence](docs/demo/iec104-loopback.md)

## Centralized monitoring and control demo

Open a 10 kV single-line diagram in the graphical editor, bind the **101 QF** circuit-breaker symbol to a status point, and watch it change from **open to closed** in the runtime view.

![Centralized monitoring screen recording: single-line editor, breaker binding, and simulated open-to-closed indication](docs/demo/central-preview.webp)

Recorded using the actual web interface with isolated test services and simulated data. No field commands were issued. [Screen configuration guide](docs/modules/集控组态与报表.md)

## Operating modes

| Mode | What operators and engineers can do |
| --- | --- |
| **Standalone acquisition & forwarding** | Configure acquisition channels, import and maintain point tables, publish IEC 104 forwarding mappings, and check live values, quality, channel health, and events. Uses local SQLite; includes a bounded SOE journal, not the managed historian or reporting system. |
| **Substation auxiliary monitoring** | Monitor station areas, floor plans, and auxiliary subsystems. Import point tables and PDF plans, match equipment to points, and review device status, alarms, trends, events, and reports. |
| **Centralized monitoring & control** | Configure multi-station acquisition, build and publish HMI screens and electrical single-line diagrams, monitor alarms and trends, and run reports. Configured IEC 104 controls and setpoints use an authenticated workflow in the managed modes. |

The mode is selected at installation. All three reuse the same React acquisition and forwarding configuration pages. Auxiliary and central projects use MySQL and share history, reporting, and authorization services.

[![Substation auxiliary monitoring overview with station areas and floor navigation](docs/images/product/auxiliary-birdseye.png)](docs/images/product/auxiliary-birdseye.png)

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
| Standalone acquisition / forwarding | **200,000 + 200,000 mappings** | An isolated Linux run verified 40 simulated IEC 104 channels × 5,000 points, plus one IEC 104 output. An independent receiver checked all addresses, values and quality after restart and a simulated input-channel disconnect. Separate tests cover multi-channel import and burst backpressure. [Restart](docs/verification/独立转发20万点首值恢复-2026-12-17.md) · [Import](docs/verification/多通道20万点表导入与重导-2026-12-17.md) · [Backpressure](docs/verification/独立转发突发过载隔离与保序-2026-12-17.md) |
| Auxiliary / central project setup | **40,000 / 100,000 rows** | Point-table budgets for the respective quick-setup paths, not sustained runtime throughput. See the separate [100,000-point central IEC 104 experiment](docs/verification/集控十万点统一104出口与告警SOE联合故障验证-2026-11-04.md). |
| Auxiliary / central historian | **50,000 selected points per project** | One point may have many samples. Isolated MySQL tests cover selection, writing, retention, and report reads; capacity is not a sample-rate or retention-duration guarantee. [Historian tests](docs/verification/辅控集控5万留史点-2026-12-17.md) · [Retention & reports](docs/verification/留史保留和报表联合验证-2026-12-17.md) |
| IEC 104 command configuration | **2,048 command points / 8,192 forwarding mappings per project** | Configuration tier, not simultaneous commands or field authorization. [Capacity tests](docs/verification/控制点2048档容量-2026-12-17.md) |

These are configuration limits or isolated test results, not field acceptance or a claim of 200,000 updates per second.

## Screenshots

Click a screenshot to open it at full size. Screens are from demonstration, review, or isolated test environments; the UI shown is Chinese.

| Standalone · Live points | Auxiliary · Floor plan | Central · Single-line diagram |
| --- | --- | --- |
| [![Live point table with channels, values, and data quality](docs/images/product/forward-realtime.png)](docs/images/product/forward-realtime.png) | [![Auxiliary monitoring on a building floor plan](docs/images/product/auxiliary-floor-plan.png)](docs/images/product/auxiliary-floor-plan.png) | [![Central monitoring rendering a 10 kV diagram template](docs/images/product/central-single-line.png)](docs/images/product/central-single-line.png) |

[Open the full screenshot tour](docs/images/product/GALLERY.md) for shared point maintenance, forwarding configuration, auxiliary subsystems, central alarms and reports.

## How a project goes live

**Import and validate point tables → maintain points and forwarding mappings → publish → verify the active version and live values.** Auxiliary adds equipment matching and PDF floor-plan placement; central adds HMI authoring and single-line diagram publishing.

The example below follows a bus-voltage measurement through the shared workflow.

[![Workflow chart: point-table import, source binding, and publication, then live display, IEC 104 forwarding, and managed history](docs/images/architecture/point-flow.en.webp)](docs/images/architecture/point-flow.en.svg)

- **Operate:** live values and quality, channel diagnostics, logs and time-stamped events. Auxiliary and central add alarms, historical trends, and Excel reports.
- **Maintain:** versioned publishing, operation receipts, configuration and instance backups, and in-place Linux updates. Protocol acknowledgments, equipment feedback, and event recovery remain distinct.
- **Start here:** [step-by-step project guide](docs/PROJECT-GUIDE.md) · [module documentation](docs/README.md) · [versioned interfaces](contracts/README.md) · [Linux deployment](packaging/product/ONE-CLICK.md).

## Architecture

Forward runs field acquisition and upstream forwarding separately from the SCADA Server. Managed deployments use mutual TLS between Forward and SCADA Server. The server owns engineering revisions, authorization and history; React uses HTTP and WebSocket rather than connecting to devices or databases. Published configuration is not treated as active until the target node confirms it.

[![System architecture: shared React Web, local and managed services, and the Forward runtime](docs/images/architecture/architecture.en.webp)](docs/images/architecture/architecture.en.svg)

### Network and communication paths

Standalone uses local Unix-socket IPC. In managed modes, Forward initiates a mutually authenticated TLS session to the center. Browsers use HTTP and WebSocket; TLS-enabled Web deployments use HTTPS and WSS. The upstream plaintext IEC 104 interface in managed modes is data-only.

[![Network links: standalone Unix socket, managed mutual TLS, and field protocol data paths](docs/images/architecture/network.en.webp)](docs/images/architecture/network.en.svg)

**Stack:** C++17, Qt 6, PowerCommFramework, React, MySQL and SQLite.
[Architecture Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [Verification index](docs/verification/README.md) · [Test entry points](tests/README.md)

## Preview and build

To browse the interface, start the standalone development preview. It does not grant device access or control permissions:

```sh
npm --prefix web ci
npm --prefix web run dev:preview
```

The native build requires CMake 3.22+, C++17, Qt 6.10+, ZLIB, OpenSSL 3.x Crypto, and a matching PowerCommFramework revision. The Web build uses Node.js 20.19+ (20.x) or 22.12+.

```sh
cmake --preset linux
cmake --build --preset linux
ctest --preset linux
```

By default, the build looks for the Framework source in a sibling directory. Set `POWERCOMMFRAMEWORK_SOURCE_DIR` to override it. For native IEC 104 control, `POWERCOMMSCADA_REQUIRE_NATIVE_104_BRIDGE=ON` checks that the SDK exposes the required interfaces. Development build dependencies and the formal delivery lock have separate acceptance criteria. [Dependencies](packaging/dependencies/README.md) · [Installation and maintenance](packaging/product/ONE-CLICK.md)

> The installer is for fresh instances and clears the specified instance directory. For existing instances, follow the backup and in-place update instructions.

---

**Portfolio focus: industrial software, SCADA, edge acquisition, and real-time data systems.** [GitHub profile](https://github.com/tiredwind2945)
