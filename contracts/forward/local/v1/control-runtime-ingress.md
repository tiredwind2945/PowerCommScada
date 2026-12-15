# Local Forward control ingress (loopback commissioning only)

The normal Local Forward process does not expose this ingress. The explicit Unix
instance option `--isolated-forward-control` selects the installed SCADA Server's
private runtime composition. It owns the same `runtime.sock` and reuses the same
acquisition runtime. Do not run it alongside the default runtime on that socket.

The instance directory and files must be owned by the service user without group
or other access. No private configuration or certificates should be committed.
A private `control-ingress.json` accepts exactly these fields:

| Field | Value |
|---|---|
| `schemaVersion` | 1 |
| `mode` | `isolated-loopback` |
| `port` | TCP port on IPv4 localhost only |
| `forwardGeneration`, `forwardSha256` | Current acquisition generation (decimal string), exact digest |
| `routeGeneration` | Exact published control route generation (decimal string) |
| `peer` | Stable upstream identity in enabled route rows |
| `requester`, `reviewer` | Each contains only `id` and a lower-case SHA-256 certificate fingerprint `sha256`. Both identities and both certificates must differ. |

The same directory holds `control-target-catalog.json`, the published routes
database, and `control-server.pem`, `control-server-key.pem` and `control-ca.pem`.
No remote, DNS, or plaintext control listener/target is added. Missing or invalid
configuration leaves acquisition running without a control listener. Changing the
enrollment, catalog or published route generation invalidates the armed snapshot.
Stopping the runtime closes the listener and abandons in-flight operations without
retry. This is not a field operating procedure.

Request certificates use the [control request schema](control-gateway-request.schema.json)
and can never approve. The separate reviewer certificate can use the same
length-prefixed JSON TLS transport with its own sequence starting at `"1"`:

- `{schemaVersion,sequence,stage:"review"}`: replies with `result:"ok"` and
  `pending` containing the unexpired pending review records among the most recent
  commands. Each contains the exact command ID, row version, requester, target,
  point, equipment, action, value, unit and deadline.
- `{schemaVersion,sequence,stage:"approve",commandId,rowVersion}`: replies
  `result:"approved"` only if the exact command transitioned to ready after
  all current checks. It does not send the command. Unsuccessful checks return
  `"rejected"`; invalid role or frame closes the connection.

Both request and review sequences are strictly increasing canonical decimal
strings. The approval references the reviewed row version, not a point/address
or a reusable permit. Protocol completion remains separate from value readback.

## Native plaintext IEC 104 relay (loopback only)

The alternative `plain104-loopback` mode reuses the chosen existing IEC 104
forwarding server. It has no review endpoint or TLS credentials and creates no
new TCP listener. Enable it only in the explicit isolated runtime with the
Framework server-setup capability.

The private ingress manifest accepts exactly seven fields in this mode:
`schemaVersion` (1), `mode` (`plain104-loopback`), `forwardGeneration`,
`forwardSha256`, `routeGeneration`, `peer` (route source label, not a
credential), and `upstreamChannel` (the active model's IEC 104 server channel
ID). Only a literal loopback listen address and literal loopback downstream
client targets are accepted. Enabled published rows must match the upstream
common address and route label; targets must have `approvalRequired: false`.
A disabled, absent or invalid manifest leaves the monitoring path unchanged.

An accepted upstream select only reserves the exact operation in that session.
An execute for the same value and action triggers the existing downstream
select/execute flow. A disconnect, an expired selection or a changed revision
does not authorize replay. The upstream execution receipt reflects the
downstream protocol result, not TI50's separate actual-value observation.
