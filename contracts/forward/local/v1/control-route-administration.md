# Local control route administration (v1)

Routes live under `/api/forward-local/v1/control-routes`. This interface never executes,
approves, releases, starts, or activates commands. It requires a current Web session.
Mutations additionally require an HTTPS origin, the existing CSRF protection, and
one authorized project binding. Write permission is rechecked before the worker commits.

- GET base: `schemaVersion, available, active, project, targetRevision, generation,
  draftSha256, published, draft, targets, permissions`. `generation` is a canonical
  integer string. `draft` is `null` when absent. `active` is false until a distinct
  runtime composition is authorized, never a synonym for published.
- POST `draft`: {schemaVersion:1, expectedGeneration, draftSha256, routes}.
- POST `publish` or `rollback`: {schemaVersion:1, expectedGeneration, draftSha256}.
  Rollback stages the previous release without republishing it.
- POST `import`: same version/compare metadata plus `package` as a JSON object.
  GET `backup` exports only routes using the [route backup schema](control-route-package.schema.json).
- Mutations return the same catalog snapshot as the GET. Published, draft and
  backup rows use exactly the route entry shape defined in the backup schema.

The target catalog is provisioned separately as a private, owner-only
`control-target-catalog.json` under the instance data directory. Its v1 envelope
contains exactly `schemaVersion, forwardGeneration, forwardSha256, targets`. The
last field is the control target-set object; the acquisition generation and digest must
match the instance's current saved acquisition configuration. An absent, invalid or
stale target catalog prevents publication. The manifest is not uploadable through
this API.

## Journal archive administration

Under `/api/forward-local/v1/control-journal` call GET `backup` for a bounded
archive, POST `preview` with `{schemaVersion:1,archive}` to obtain the full archive
digest and counts, and POST `recover` with the same archive, `expectedSha256` and
`confirmation:"仅恢复历史"`. Preview uses an isolated scratch journal. Recovery
checks the digest before opening the instance journal, appends only verified history,
and is forbidden while any local commands are pending or the live control owner is
holding the journal. In-flight restored commands retain an unknown-result interlock.
`active:false` always applies; neither endpoint clears an interlock or permits dispatch.

The runtime also exposes an internal, read-only `controlPreflight` request over
the existing private local socket. It checks the active acquisition generation
and digest, IEC 104 client binding/CA, and fresh non-test evidence from the
current acquisition channel generation. The reply reports channel and observation
generations separately, and the local client rejects mismatches, stale data and
replies from another instance or configuration. A successful response proves only that context. It explicitly
returns `executionSupported:false`: the query neither grants control nor dispatches.
