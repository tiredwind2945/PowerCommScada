# Local Forward control ingress (loopback commissioning only)

On Unix, the ordinary Forward instance starts the installed SCADA Server's local
runtime composition. It uses the existing private `runtime.sock` and one
acquisition runtime. The former `--isolated-forward-control` option is no longer
required. Do not start a second runtime on the same socket.

The separate certificate profile below stays opt-in. Where a valid published
no-approval route set has been published for startup activation, the built-in
plaintext loopback profile below needs neither a startup option nor a separate
ingress manifest. Legacy publications stay configuration-only until re-published
with the current publication intent.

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

The `plain104-loopback` mode reuses the existing IEC 104 forwarding server
with no review endpoint, TLS credentials or new TCP listener. In a normal
instance without `control-ingress.json`, it is selected on activation or a verified publication reload when the
current catalog and published routes match the active acquisition generation
and the publication recorded activation intent. The publish request may
include `activationPolicy: "local104OnActivation"`; omitting it (including an
old client or legacy release) means configuration only. The intent is committed
with the exact route generation and digest, never retroactively granted by a
database upgrade or restored from a route backup. Enabled routes must use one upstream label and common address, and
must resolve to exactly one enabled existing loopback forwarding destination
with that common address. Non-loopback or ambiguous endpoints, absent/disabled
routes and stale bindings cannot send commands. Changes to published routes
fence the previous control path immediately. The publisher requests one bounded
reload of the exact route generation from the existing private runtime socket.
The runtime verifies the active acquisition generation and digest before applying
the published routing. It does not restart collection or the listener. Previous
selects and queued external control requests do not carry across the switch.
Sessions with unresolved control requests may be closed; no command is resent.
A stopped or incompatible runtime does not claim a live apply; the next activation
still rechecks the published configuration. Normal telemetry does not require
control routes.

For explicit channel selection in isolated testing, the optional private
ingress manifest accepts the fields below.

The private ingress manifest accepts exactly seven fields in this mode:
`schemaVersion` (1), `mode` (`plain104-loopback`), `forwardGeneration`,
`forwardSha256`, `routeGeneration`, `peer` (route source label, not a
credential), and `upstreamChannel` (the active model's IEC 104 server channel
ID). Only a literal loopback listen address and literal loopback downstream
client targets are accepted. Enabled published rows must match the upstream
common address and route label; targets must have `approvalRequired: false`.
An invalid explicit manifest does not fall back to automatic control. Missing
or invalid candidates leave the monitoring path unchanged.

An accepted upstream select only reserves the exact operation in that session.
An execute for the same value and action triggers the existing downstream
select/execute flow. A disconnect, an expired selection or a changed revision
does not authorize replay. The upstream execution receipt reflects the
downstream protocol result, not TI50's separate actual-value observation.
