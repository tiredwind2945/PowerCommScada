# PowerCommSCADA screenshot tour

[Project homepage](../../../README.md) · [简体中文](GALLERY.zh-CN.md)

Click any screenshot for its full-size version. These captures show the Chinese UI with demonstration, review, or synthetic test data, not a live field deployment.

## Standalone acquisition & forwarding

**Live point table.** Select a channel and inspect input point values, timestamps, and quality flags from simulated IEC 104 devices.

[![Live IEC 104 acquisition point table](forward-realtime.png)](forward-realtime.png)

## Shared engineering pages

**Acquisition point maintenance.** The common engineering page separates acquisition configuration from point maintenance and groups point types into tabs. The screenshot uses synthetic data.

[![Shared acquisition point-maintenance page](shared-point-maintenance.png)](shared-point-maintenance.png)

**Forwarding configuration.** An isolated fixture shows how an IEC 104 destination, its common address, and its source-point selection fit together. [Open the forwarding configuration capture](../../verification/images/shared-business-20261113/central-forwarding-1366.png).

## Substation auxiliary monitoring

| Station overview | Floor-plan view |
| --- | --- |
| [![Station bird's-eye overview](auxiliary-birdseye.png)](auxiliary-birdseye.png) | [![Equipment placed on a building floor plan](auxiliary-floor-plan.png)](auxiliary-floor-plan.png) |
| Navigate station areas and floors. | Locate equipment on a plan and inspect status. |

| Subsystem overview | Physical security |
| --- | --- |
| [![Auxiliary subsystem overview](auxiliary-overview.png)](auxiliary-overview.png) | [![Security monitoring device locations](auxiliary-security-monitoring.png)](auxiliary-security-monitoring.png) |
| Browse the auxiliary monitoring subsystems. | See the distribution of monitored security devices. |

## Centralized monitoring & control

**Electrical single-line diagram.** The real runtime screen renders the built-in 10 kV template in an isolated fixture. Unbound placeholders do not represent live equipment.

[![Central-control runtime showing the 10 kV electrical template](central-single-line.png)](central-single-line.png)

| Reports | Alarms |
| --- | --- |
| [![Central report generated from synthetic measurements](central-reports.png)](central-reports.png) | [![Central alarm status list with synthetic rules](../../verification/evidence/auxiliary-appearance-20261126/appearance-verified/central-alarms-1366.png)](../../verification/evidence/auxiliary-appearance-20261126/appearance-verified/central-alarms-1366.png) |
| Query a time window, inspect tabular results, and export. | Inspect alarm state, filter rules, and review acknowledgments. |
