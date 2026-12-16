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

For the normal Unix loopback runtime, a new publish request may explicitly add
`activationPolicy: "local104OnActivation"` as described in [control runtime
ingress](control-runtime-ingress.md). Publication never sends commands. After
committing the routes, it requests an in-place reload if the normal local runtime
is already running. The publish receipt can include `runtimeApplyState`:
`active` (mapping loaded), `disabled` (no enabled mappings),
`notApplied` (runtime could not apply the published version), or `unknown`
(no verified runtime response). This status does not prove device readiness or
execution. Old publications and requests with no policy remain configuration
only. Backup, import and rollback never carry this intent.

### Acquisition-side control points

The **采集点维护** workspace uses the separate `GET /api/forward-local/v1/control-targets`
catalog. Telemetry and counter maintenance do not write it. A target describes a downstream
command IOA and its related acquisition observations; the forwarding route
separately assigns the upper-station IOA. TI45 accepts a single-point
observation for the device. TI50 requires a distinct readback measurement on
the same acquisition channel, matching units, range and a readback tolerance.

The maintenance form stages each row in memory. The toolbar submits
`POST /api/forward-local/v1/control-targets/apply` with `schemaVersion:1`,
`acquisitionSha256`, `expectedCatalogSha256`, and at most 256 operations.
Each operation is `{action:"save",target:{…}}` or
`{action:"remove",targetId:"…"}`. A new target can specify
`afterTargetId` for a same-channel, same-family reference already in the
catalog. Insertion changes list order, not existing device command addresses.
A rejected operation leaves the whole catalog unchanged.

The catalog's `/apply`, `/save` and `/remove` actions are authenticated HTTPS configuration
writes with CSRF, checked acquisition and catalog digests, and the existing
project point and control configuration permissions. They never open an
executor or publish a forwarding route. A target used by a forwarding draft,
published or rollback route cannot be changed from this interface. Older
approval, interlock or advanced target definitions remain visible and are
not flattened by the simple editor. If the acquisition generation changes,
the old bound catalog stays inactive and must be reconciled before editing.
The read endpoint can include reference-only `reviewReferences` from a
structurally valid stale catalog so that publication can flag dependencies.
This readback never authorizes old bindings or restores control eligibility.

`POST /api/forward-local/v1/control-routes/retry-apply` reuses the publication
permission and session/CSRF checks. It accepts only
`{schemaVersion:1, expectedGeneration:"…"}`. The generation must be exactly
the current publication and already have the local IEC 104 activation policy.
This operation does not save a draft, publish, change the policy, or dispatch a
command. It returns the normal snapshot with the hot-reload receipt
(`runtimeApplyState` and, when applicable, `runtimeApplyReason`). Retrying a
generation that was already hot-loaded in the same acquisition activation
does not replace or reinitialize its owner.

### 104 上级下令模式（仅本机回环）

路由可选 `upstreamMode: "direct"`；省略即「预置后执行」，保留既有路由、备份和摘要的规范编码。其他取值（含 `null`）无效。同一主站、公共地址、命令点号及命令类型的分合路由必须采用同一模式。授权的本机维护接口可随草稿保存该字段，包含此字段的草稿只能以既有 `local104OnActivation` 策略发布；该字段不向认证网关开放直控，不改变下游预置、设备联锁、点位匹配或反馈规则。界面通过转发通道统一设置，不在单点表单提供开关。

需要与 PowerCommFramework 配套构建（Core 1.6 / App 0.11，带 `POWERCOMM_IEC104_EXTERNAL_DIRECT_V1`）。含直控点的运行映射热加载时，104 监听保持，但上级会话必须重新连接；旧会话的待执行命令不能用于新映射。未勾选直控的地址不会回退到直控。下游已提交但没有可信结果时，按结果未知处理，不自动补发。

### 104 下游设备执行模式（仅本机回环）

通过既有授权控制点保存接口，可在 `target` 内传 `downstreamMode: "direct"` 或 `"selectBeforeExecute"`。省略时，新点默认预置，已有点保留原模式；读回只对直控点附加 `downstreamMode: "direct"`，界面通过采集通道统一设置，不在单点表单提供开关。正式控制目标的规范字段 `protocolControl.selectBeforeExecute` 始终是布尔值，并参与执行身份摘要；当前只有本机回环转发执行路径允许 `false`，不能借此改变托管协议、独立审批网关或联锁反馈策略。
同一下游通道、公共地址、命令点号及命令类型的分合控制点必须同模式。下游直控需配套 App 的 `POWERCOMM_APP_IEC104_DIRECT_EXECUTE_V1`，上级下令模式与下游执行方式独立。下游直控发送前仍持久化执行意图，执行记录没有预置编号；失联或回执未知时保持原有资源锁定和人工核对语义。

### 转发通道统一下令方式

`POST draft` 可携带完整的 `channelModes` 对象，键为本机唯一 IEC104 转发目标的公共地址（十进制字符串），值为 `direct` 或 `selectBeforeExecute`。保存时该通道的遥控和遥调路由必须同时与所选方式匹配，重复公共地址不能修改。读回在有值时返回 `publishedModes`、`draftModes`；备份中的 `channelModes` 可选，存在时与路由共同纳入规范摘要。未配置该字段的旧发布按各路由原有方式执行，不自动迁移。保存配置和发布均不发送设备命令。

### 采集通道统一执行方式

控制目录读取返回 `channelModes`，键为已启用的 IEC 104 采集通道 ID，值为 `direct` 或 `selectBeforeExecute`。旧目录该字段为空；无显式默认值的已有目标保持各自的有效方式，新目标默认预置后执行。

通过既有 `POST /control-targets/apply` 及采集/目录摘要比较，将 `{action:"channelMode",channelMode:{channelId,mode}}` 与目标目录原子保存。该通道的遥控和遥调同时更新，新点继承；与显式通道方式冲突的单点写入被拒绝。转发草稿、发布或回退版本引用的目标和旧版只读目标仍受原有保护，任一受保护目标需要改变时整次拒绝。接口不下发命令，也不自动重新加载运行实例。

### Configuration capacity

The standalone project supports 2,048 distinct downstream IEC 104 control
addresses (channel, CA, IOA and command type), up to 4,096 action rows
(open/close may share an address), and 8,192 forwarding routes. The route
payload is limited to 8 MiB, the private target catalog to 16 MiB.
Per-edit target batches remain limited to 256 operations. The native IEC 104
listener still accepts at most 4,096 distinct upstream addresses per supported
command type; route storage and command concurrency are separate limits.
