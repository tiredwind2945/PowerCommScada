# PowerCommSCADA project guide

[Project homepage](../README.md) · [简体中文](PROJECT-GUIDE.zh-CN.md) · [Screenshot tour](images/product/GALLERY.md)

Use this guide to follow the path from a device point table to an active project, and to find the implementation and evidence behind the operator screens.

## From point table to active project

1. **Configure the sources.** Add acquisition channels and import point tables per channel. Preview sheets, column mapping, point types, units, and addresses before applying. For IEC 61850 MMS, use the station SCL model to select data references and report configuration as applicable. On re-import, review changes to existing point identities and forwarding references. [Acquisition and forwarding](modules/采集与转发.md)
2. **Build the operating view.** In standalone mode, map points to an upstream destination and inspect live values. In auxiliary mode, review equipment matches, import PDF floor plans, and confirm locations. In central mode, build a screen or single-line diagram, bind it to logical points, and publish it. [Auxiliary workflow](modules/辅控建站与监控.md) · [Central HMI workflow](modules/集控组态与报表.md)
3. **Publish and verify.** Check the draft and publish the selected version. Confirm that the runtime actually loaded the intended generation, then verify channel state and first values. Saved, published, and active are distinct states even when one button starts the workflow. If a result is unknown, look up the original receipt instead of repeating the write. [Configuration lifecycle](modules/工程配置与备份.md) · [Runtime verification](interfaces/发布实际状态核查.md)

## What operators can inspect

| Area | What the application shows |
| --- | --- |
| **Live data and channels** | Point values, quality and timestamps; channel state; stale or not-yet-synchronized values are not presented as current. A snapshot precedes the live subscription. [Runtime data](modules/运行数据与业务规则.md) |
| **Logs and sequence of events (SOE)** | A shared workspace separates runtime logs from point transitions. Look up events by point and time; source and receive time are separate. Standalone uses a local journal bounded to 7 days, 100,000 records or 48 MiB of event payload, whichever limit is reached first. Managed history is queried from MySQL within the reader's project and point scope. A link reconnect is **not** evidence that every event was recovered. [Standalone SOE](interfaces/独立转发SOE历史与缺口诊断.md) · [Managed SOE](interfaces/纳管SOE历史与缺口诊断.md) |
| **Alarms, trends and reports** | Auxiliary and central share history and reporting. Review alarm activation, recovery and acknowledgment separately. Select history points and query trends or generate time-based, statistical or event reports; supported reports can be exported to Excel. Query scope and retention affect what is returned. [History and retention](interfaces/历史导出聚合与保留清理.md) · [Reports](../contracts/report/v1/README.md) |
| **Authorized control** | Control is off by default. In managed modes, identity, target permissions, interlocks, and the active configuration apply before execution. A command acknowledgment is not equipment feedback; an uncertain result is not automatically resent. [Control workflow and limits](forward/acceptance/managed-iec104-control-ingress.md) |
| **Maintenance and recovery** | Configuration or project archives and full-instance backups serve different purposes. Check the contents and recovery prerequisites for the archive kind; a configuration backup is not a history/database backup. Restore and reactivation are separate operations. [Backup and recovery](modules/工程配置与备份.md) |

## Ways to try or inspect it

| Goal | Where to start |
| --- | --- |
| **Browse without devices** | [Screenshots](images/product/GALLERY.md) or the [local development preview](../README.md#preview-and-build). The preview is separate from the product runtime and uses demonstration data. |
| **Build and test** | [Build requirements](../README.md#preview-and-build) and [test entry points](../tests/README.md). Native builds require a matching external PowerCommFramework dependency. |
| **Install a new instance** | [Linux installation guide](../packaging/product/ONE-CLICK.md). Start with a complete package and a dedicated empty instance directory. Standalone uses SQLite; auxiliary and central use MySQL. The fresh installer clears the target directory, so use the separate in-place update procedure for existing installations. |
| **Review the evidence** | [Verification index](verification/README.md) and [capacity notes on the homepage](../README.md#capacity-and-test-evidence). These distinguish UI fixtures, protocol loopback, database integration, and isolated load tests. Check the test scope before drawing field conclusions. |

## Three engineering cases

- **Forwarding under burst load.** The 40-channel loopback test compared the connected receiver's actual change stream separately from the values returned by a general interrogation. In the final run the healthy receiver got 200,000 changes before interrogation, while the slow receiver was disconnected independently. That is a burst result on test hardware, not a sustained rate. [Burst and backpressure evidence](verification/独立转发突发过载隔离与保序-2026-12-17.md)
- **Timed events after reconnect.** In an isolated IEC 104 test, an upstream receiver and the local event buffer were checked against 3,600 timed indications. Previously missed events replayed by the simulator remained historical and did not overwrite newer live values. [SOE ordering and recovery](verification/独立IEC104带时标SOE与断线恢复-2026-12-17.md)
- **Reports while history is being retained and cleaned up.** An isolated MySQL test generated a 100-point, 31-day report alongside ingestion and retention cleanup. Its web, Excel, and print views use the same frozen result, and clearing older samples does not rewrite an existing report. [Joint history and reporting test](verification/留史保留和报表联合验证-2026-12-17.md)

## Repository map

| Directory | What to look for |
| --- | --- |
| [`web/`](../web/) | React hosts, workspaces, shared configuration components, HMI editor and runtime. |
| [`server/`](../server/) | SCADA service domains and adapters; [`server/forward/`](../server/forward/) is the separate Forward service. |
| [`contracts/`](../contracts/) | Versioned HTTP, WebSocket, runtime, project, and data contracts. |
| [`packaging/`](../packaging/) and [`install/`](../install/) | Dependency locks, package building, installation, and machine-local maintenance. |
| [`tests/`](../tests/) and [`docs/verification/`](verification/) | Automated suites, simulators, procedures, and acceptance records. |

[Architecture Wiki](https://github.com/tiredwind2945/PowerCommScada/wiki) · [Module documentation](README.md) · [GitHub profile](https://github.com/tiredwind2945)
