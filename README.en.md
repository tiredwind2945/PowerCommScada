# PowerCommSCADA

[中文](README.md) · **English**

**A substation SCADA application for electric power systems.** It covers IEC 104 / IEC 61850 MMS acquisition, point-table maintenance, and forwarding, as well as station monitoring, HMI configuration, alarms, historical data, and authorized control.

`C++17 / Qt 6` · `React` · `IEC 60870-5-104` · `IEC 61850 MMS` · `MySQL / SQLite`

[Screenshots](#screenshots) · [Engineering highlights](#engineering-highlights) · [Architecture Wiki (Chinese)](https://github.com/tiredwind2945/PowerCommScada/wiki) · [Validation](#validation) · [Preview and build](#preview-and-build)

## Screenshots

| Acquisition & forwarding · live point table | Substation auxiliary systems · station overview |
| --- | --- |
| [![Live point table showing acquisition channels, values, and data quality](docs/images/product/forward-realtime.png)](docs/images/product/forward-realtime.png) | [![Bird's-eye view of a substation with equipment areas, floor links, and an alarm summary](docs/images/product/auxiliary-birdseye.png)](docs/images/product/auxiliary-birdseye.png) |
| Point values, quality flags, and receive times from an IEC 104 simulator. | Equipment location and status across station areas and floors in a review instance. |

[Floor plan](docs/images/product/auxiliary-floor-plan.png) · [Subsystem overview](docs/images/product/auxiliary-overview.png) · [Physical security device view](docs/images/product/auxiliary-security-monitoring.png)

## Three operating modes, one Web application

| Mode | Typical workflow | Storage |
| --- | --- | --- |
| **Acquisition & forwarding** | Configure channels → maintain point tables → map points for upstream delivery → inspect live values and communication issues | SQLite |
| **Substation auxiliary systems** | Import point tables and PDF drawings → match equipment and review its location → monitor equipment and alarms by station area, floor, or subsystem | MySQL |
| **Centralized monitoring & control** | Configure acquisition → build HMI screens and electrical single-line diagrams → publish → view live data, alarms, trends, SOE, and reports | MySQL |

The operating mode is chosen at installation. All three modes share a React application shell and point-maintenance components. Standalone acquisition and forwarding do not run SCADA alarm rules or retain long-term history.

## Engineering highlights

- **Acquisition is separate from central services.** Forward acquires and forwards data independently. SCADA Server handles engineering configuration, authorization, live subscriptions, alarms, and history. Managed nodes use mutual TLS; station protocols and runtime orchestration reuse PowerCommFramework.
- **Configuration has three distinct states: draft, published, and active on the node.** Published runtime bundles are assigned by node, and the node confirms what is active. The browser does not connect to devices or databases. Data retains source identity, timestamps, and quality, and clients read a snapshot before subscribing to changes.
- **A protocol acknowledgment is separate from device feedback.** The authenticated central application supports configured IEC 104 control and setpoint targets. Select-before-operate and direct execution were both tested in isolation. Direct execution skips protocol selection but keeps authorization, independent approval, and independent feedback. An unknown outcome is investigated against the original command without an automatic resend. **The upstream plaintext IEC 104 interface in the managed modes forwards data only; it does not accept control commands.**

```mermaid
flowchart LR
    Devices["Devices / IEDs"] -->|"IEC 104 / IEC 61850 MMS"| Forward["Forward: acquisition and forwarding"]
    Forward -->|"IEC 104 data"| Master["Upstream system"]
    Forward -->|"Mutual TLS: points and SOE"| Center["SCADA Server"]
    Center -->|"Mutual TLS: published configuration and authorized commands"| Forward
    Center <-->|"HTTP / WebSocket"| Web["React: three workspaces"]
    Center --- MySQL[("Managed SCADA: MySQL")]
```

[Architecture](docs/architecture/架构视图.md) · [Module documentation](docs/README.md) · [Control validation and boundaries](docs/forward/acceptance/managed-iec104-control-ingress.md)

## Validation

- **200,000-point restart experiment.** On one Linux host with simulated IEC 104 sources and a separate MySQL instance, the receiver checked all 200,000 addresses and their values and quality. The report separates input readiness, outbound model readiness, and complete delivery to the receiver. It also records unsuccessful runs and a candidate optimization. The point count describes this test fixture, not a field capacity guarantee. [Conditions and raw evidence](docs/verification/20万点IEC104重启与高密度月报-2026-12-02.md)
- **Protocol, publishing, and UI regression.** The repository contains tests and validation records for IEC 104 / MMS acquisition, publishing and rollback, authorized control, independent device feedback, and shared pages. Field acceptance, sustained operation, and release eligibility are evaluated separately. [Validation index](docs/verification/README.md) · [Test entry points](tests/README.md)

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
