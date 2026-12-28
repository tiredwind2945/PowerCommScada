"use strict";

// Real shipped pages/APIs, independent product processes and the open-loop
// IEC104 fixture. SQL below is read-only and restricted to the runner's private
// disposable database. No business records or browser state are injected.
const assert = require("node:assert/strict");
const fs = require("node:fs"), path = require("node:path");
const {promisify} = require("node:util");
const execFile = promisify(require("node:child_process").execFile);
const {setTimeout: delay} = require("node:timers/promises");
const targets = require("../performance/auxiliary-mixed-targets.json");

exports.run = async function run({page, context, browser, origin, login, loginPassword,
  createdPoint, publish, readPublication, readPoint, status,
  control, until, enterRestoredWorkspace}) {
  const mode = process.env.POWERCOMMSCADA_LOOP_AUX_MODE || "smoke";
  const profile = targets.modes[mode];
  const filename = process.env.POWERCOMMSCADA_LOOP_RTDB_EVIDENCE;
  assert.ok(profile && filename && !fs.existsSync(filename), "known mode and fresh evidence file");
  const evidence = {schemaVersion: 1, scope: "auxiliary-mixed-real-chain", mode,
    complete: false, qualified: false, startedAt: new Date().toISOString(), targets, profile,
    businessHealthScope: "Require zero history, alarm, calculation and calculated alarm rejections and failures during live load, before shutdown, after recovery and after drain. Check calculated alarms while waiting for the new baseline too.",
    recoveryScope: "Original observations are durably replayed; ordinary alarms and realtime/calculated history resume from a fresh live baseline, without offline replay.",
    windows: [], phases: [], browser: [], privateSqlReadOnly: true};
  const save = () => {fs.mkdirSync(path.dirname(filename), {recursive: true});
    fs.writeFileSync(filename, JSON.stringify(evidence, null, 2) + "\n");};
  const readers = [];
  let manifest, rawStream, baseline, measurementStart, lastActivity = 0;
  const catchupPendingMaximum = 32768, catchupSteadySamples = 3;
  const phase = name => {evidence.phase = name; evidence.phases.push({name, at: new Date().toISOString()});
    console.log(`Auxiliary mixed ${mode}: ${name}`); save();};
  const sqlId = value => {assert.match(value, /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/); return `'${value}'`;};
  const guardProbe = "START TRANSACTION; SELECT JSON_OBJECT('locked',1) FROM history_retention_heads "
    + "WHERE project_id='instance-retention-guard' AND point_id='retention-guard' AND kind='guard' FOR UPDATE; "
    + "SELECT JSON_OBJECT('interrupted',SLEEP(2.3)); ROLLBACK";
  const alarmProbe = "START TRANSACTION; SELECT JSON_OBJECT('locked',1) FROM project_alarm_rules FOR UPDATE NOWAIT; "
    + "SELECT JSON_OBJECT('interrupted',SLEEP(3.2)); ROLLBACK";
  const renewalProbe = "START TRANSACTION; SELECT JSON_OBJECT('locked',1) FROM iam_sessions FOR UPDATE; "
    + "SELECT JSON_OBJECT('interrupted',SLEEP(2.5)); ROLLBACK";
  const sql = async (query, timeout = 15000) => {
    const database = process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE;
    const socket = process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET;
    assert.match(database || "", /^powercommscada_loop_[A-Za-z0-9_]+$/);
    assert.ok(socket && path.isAbsolute(socket) && path.basename(socket) === "mysql.sock");
    assert.equal(process.env.POWERCOMMSCADA_TEST_MYSQL_ALLOW_MIGRATION, "1");
    if (query === guardProbe || query === alarmProbe || query === renewalProbe) {
      assert.equal(process.env.POWERCOMMSCADA_LOOP_AUX_PRESSURE_PROBE, "1");
      assert.equal(mode, "smoke");
      assert.equal(evidence.mysqlProfile, "managed");
    } else assert.match(query, /^SELECT /);
    const result = await execFile(process.env.POWERCOMMSCADA_LOOP_MYSQL_CLIENT || "mysql",
      ["--no-defaults", "--protocol=SOCKET", "--host=localhost", `--socket=${socket}`, "-uroot", `--database=${database}`,
        "--batch", "--raw", "--skip-column-names", "--execute", query],
      {timeout, maxBuffer: 2 * 1024 * 1024, env: {...process.env,
        MYSQL_PWD: process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD || ""}});
    return result.stdout.trim().split("\n").filter(Boolean).map(line => JSON.parse(line));
  };
  const get = async (route, client = context, allowFence = false) => {
    const response = await client.request.get(origin + route, {timeout: 10000});
    const body = await response.json();
    if (allowFence && [401, 403, 409, 503].includes(response.status())) return null;
    assert.equal(response.status(), 200, `${route}: ${JSON.stringify(body)}`);
    return body;
  };
  const health = () => get("/api/v1/health");
  const mysqlCounters = async () => {
    const fields = [
      "Innodb_data_written", "Innodb_os_log_written", "Innodb_log_waits", "Innodb_deadlocks",
      "Innodb_row_lock_time", "Innodb_row_lock_waits", "Innodb_row_lock_time_max",
      "Innodb_redo_log_checkpoint_lsn", "Innodb_redo_log_current_lsn", "Innodb_redo_log_flushed_to_disk_lsn",
      "Innodb_redo_log_capacity_resized", "Innodb_redo_log_logical_size", "Innodb_redo_log_physical_size",
      "Innodb_buffer_pool_wait_free", "Innodb_buffer_pool_pages_dirty", "Innodb_buffer_pool_pages_flushed",
      "Innodb_buffer_pool_pages_total", "Innodb_buffer_pool_pages_free",
      "Innodb_buffer_pool_reads", "Innodb_buffer_pool_read_requests", "Innodb_data_pending_writes",
      "Innodb_data_pending_fsyncs", "Innodb_data_fsyncs", "Com_commit", "Innodb_log_writes"
    ];
    // Keep WRITE and MISC distinct. MISC can include flushes as well as
    // other file operations, so it is not a direct measure of fsync time.
    // Keep cumulative integers exact until we compute interval differences.
    const [{status, files, deadlocks, commits}] = await sql(`SELECT JSON_OBJECT(
      'deadlocks', (SELECT CAST(COUNT AS CHAR) FROM information_schema.innodb_metrics
        WHERE NAME='lock_deadlocks' AND STATUS='enabled'),
      'commits', (SELECT CAST(s.COUNT_STAR AS CHAR)
        FROM performance_schema.events_statements_summary_global_by_event_name AS s
        JOIN performance_schema.setup_instruments AS si ON si.NAME=s.EVENT_NAME AND si.ENABLED='YES'
        WHERE s.EVENT_NAME='statement/sql/commit'),
      'status', (SELECT JSON_OBJECTAGG(variable_name, variable_value)
        FROM performance_schema.global_status WHERE variable_name IN ('${fields.join("','")}')),
      'files', JSON_OBJECTAGG(f.EVENT_NAME, JSON_OBJECT(
        'count', CAST(f.COUNT_WRITE AS CHAR),
        'miscCount', CAST(f.COUNT_MISC AS CHAR),
        'miscPicoseconds', IF(i.TIMED='YES', CAST(f.SUM_TIMER_MISC AS CHAR), NULL),
        'picoseconds', IF(i.TIMED='YES', CAST(f.SUM_TIMER_WRITE AS CHAR), NULL))))
      FROM performance_schema.file_summary_by_event_name AS f
      JOIN performance_schema.setup_instruments AS i ON i.NAME=f.EVENT_NAME AND i.ENABLED='YES'
      WHERE f.EVENT_NAME IN ('wait/io/file/innodb/innodb_data_file','wait/io/file/innodb/innodb_log_file')`);
    const counters = Object.fromEntries(fields.map(name => [name, status?.[name] ?? null]));
    counters.Innodb_deadlocks ??= deadlocks ?? null;
    // global_status can omit Com_* counters. The fallback counts completed
    // explicit COMMIT statements across this disposable server only.
    counters.Com_commit ??= commits ?? null;
    for (const [kind, event] of [["data", "innodb_data_file"], ["redo", "innodb_log_file"]]) {
      const file = files?.[`wait/io/file/innodb/${event}`];
      counters[`Innodb_${kind}_file_write_count`] = file?.count ?? null;
      counters[`Innodb_${kind}_file_write_picoseconds`] = file?.picoseconds ?? null;
      counters[`Innodb_${kind}_file_misc_count`] = file?.miscCount ?? null;
      counters[`Innodb_${kind}_file_misc_picoseconds`] = file?.miscPicoseconds ?? null;
    }
    return counters;
  };
  const mysqlStatementTimings = () => sql("SELECT JSON_OBJECT('digest',DIGEST,'statement',DIGEST_TEXT,"
    + "'count',CAST(COUNT_STAR AS CHAR),'waitPicoseconds',CAST(SUM_TIMER_WAIT AS CHAR),"
    + "'lockPicoseconds',CAST(SUM_LOCK_TIME AS CHAR),'maximumWaitPicoseconds',CAST(MAX_TIMER_WAIT AS CHAR)) "
    + "FROM performance_schema.events_statements_summary_by_digest WHERE SCHEMA_NAME=DATABASE() AND DIGEST IS NOT NULL LIMIT 1000");
  const rawHead = async () => (await sql("SELECT JSON_OBJECT('streamId',stream_id,'nextSequence',CAST(next_sequence AS CHAR),"
    + "'captureClosed',capture_closed,'captureId',capture_id,'monotonicEpoch',monotonic_epoch,"
    + "'schemaVersion',record_schema_version) FROM recovery_observation_streams WHERE stream_id=" + sqlId(rawStream)))[0] || null;
  const localStream = state => state.observations.databases.flatMap(db => db.streams || [])
    .find(stream => stream.streamId === rawStream);
  const boundaries = () => get("/api/v1/alarms/observation-recovery/boundaries?projectId=default-project&nodeId=loop-node", context, true);
  // A current display stream is not a durable business baseline. The public
  // boundary API omits the point stream identity. Correlate it using only the
  // runner's private read-only SQL path, just as in auxiliary_rtdb_scenario.
  const businessBoundary = async (point, frontier) => {
    if (point.availability !== "current" || point.configRevision !== manifest.revisionId
        || point.streamId === evidence.beforeOutage.point.streamId) return null;
    const rows = (await boundaries())?.boundaries || [];
    const candidates = rows.filter(row => row.streamId === rawStream && row.captureId === baseline.captureId
      && row.monotonicEpoch === baseline.monotonicEpoch && row.configRevision === manifest.revisionId
      && row.rawPrefixPersisted === true && row.captureClosed === false && row.checkpointCount === targets.alarmRules
      && BigInt(row.nextSequence) >= BigInt(frontier));
    if (!candidates.length) return null;
    const matching = await sql("SELECT JSON_OBJECT('boundaryId',boundary_id,"
      + "'pointStreamId',JSON_UNQUOTE(JSON_EXTRACT(CONVERT(boundary_json USING utf8mb4),'$.pointStreamId')),"
      + "'sessionEpoch',JSON_UNQUOTE(JSON_EXTRACT(CONVERT(boundary_json USING utf8mb4),'$.sessionEpoch')),"
      + "'instanceId',JSON_UNQUOTE(JSON_EXTRACT(CONVERT(boundary_json USING utf8mb4),'$.instanceId')))"
      + " FROM recovery_observation_boundaries WHERE stream_id=" + sqlId(rawStream)
      + " AND boundary_id IN (" + candidates.map(row => sqlId(row.boundaryId)).join(",") + ")");
    const identity = matching.find(row => row.pointStreamId === point.streamId
      && row.sessionEpoch === point.sessionEpoch && row.instanceId === point.instanceId);
    return identity ? {...candidates.find(row => row.boundaryId === identity.boundaryId), ...identity} : null;
  };
  const assertSource = source => {
    assert.equal(source.sourcePoints, targets.sourcePoints);
    assert.equal(source.auxMixed, true);
    assert.equal(source.frameSchedule, targets.sourceFrameSchedule);
    assert.equal(source.framesPerCycle, targets.sourceFramesPerCycle);
    assert.equal(source.maximumCatchupObservations, targets.sourceMaximumCatchupObservations);
    assert.deepEqual(source.groups.map(group => group.name).sort(),
      Object.keys(targets.sourceGroupFramesPerCycle).sort(), "exact frozen source groups");
    assert.equal(source.groups.reduce((total, group) => total + group.framesPerCycle, 0), source.framesPerCycle);
    for (const group of source.groups)
      assert.equal(group.framesPerCycle, targets.sourceGroupFramesPerCycle[group.name], `${group.name} full frames per cycle`);
    const frameFields = ["framesOffered", "framesAccepted", "framesCompleted", "framesRejected", "framesErrors"];
    for (const counters of [source, ...source.groups]) {
      const name = counters.name || "source";
      for (const field of frameFields) {
        assert.equal(typeof counters[field], "string", `${name} ${field} is a decimal string`);
        assert.match(counters[field], /^(0|[1-9][0-9]*)$/);
      }
      assert.equal(counters.framesRejected, "0", `${name} frame scheduling or admission rejections`);
      assert.equal(counters.framesErrors, "0", `${name} source protocol frame failures`);
      assert.equal(BigInt(counters.framesOffered), BigInt(counters.framesAccepted) + BigInt(counters.framesRejected),
        `${name} offered frame conservation`);
      assert.ok(BigInt(counters.framesAccepted) >= BigInt(counters.framesCompleted) + BigInt(counters.framesErrors),
        `${name} accepted frame completion bound`);
    }
    assert.ok(Number.isSafeInteger(source.pending) && source.pending >= 0);
    assert.equal(BigInt(source.framesAccepted), BigInt(source.framesCompleted) + BigInt(source.framesErrors)
      + BigInt(source.pending), "accepted frames are completed, failed or explicitly pending");
    for (const field of frameFields)
      assert.equal(source.groups.reduce((sum, group) => sum + BigInt(group[field]), 0n), BigInt(source[field]),
        `source group ${field} totals`);
    for (const name of ["rejected", "errors"]) assert.equal(source[name], "0", `source ${name}`);
    for (const group of source.groups) {
      assert.equal(group.rejected, "0", `${group.name} rejected`);
      assert.equal(group.errors, "0", `${group.name} errors`);
      assert.equal(group.accepted, group.offered, `${group.name} acceptance`);
    }
    assert.equal(source.accepted, source.offered);
    for (const name of ["offered", "accepted", "completed", "rejected", "errors"])
      assert.equal(source.groups.reduce((sum, group) => sum + BigInt(group[name]), 0n), BigInt(source[name]),
        `source group ${name} totals`);
  };
  const assertResources = state => {
    for (const [service, limit] of [["forward", targets.limits.forwardRssMiB],
      ["scada", targets.limits.scadaRssMiB]]) {
      const sample = state[service];
      if (!sample.running) continue;
      assert.equal(sample.available, true, `${service} resource evidence available`);
      assert.ok(BigInt(sample.rssBytes) <= BigInt(limit) * 1024n * 1024n,
        `${service} RSS ${sample.rssBytes} exceeds ${limit} MiB`);
    }
  };
  const assertCalculatedAlarms = snapshot => {
    const checks = snapshot.checks.filter(item => item.name === "calculated-alarms");
    assert.equal(checks.length, 1, "calculated-alarms health evidence");
    const check = checks[0];
    assert.equal(check.status, "ok", `calculated-alarms: ${check.detail}`);
    for (const key of ["rejected", "failed"])
      assert.match(check.detail, new RegExp(`(?:^|; )${key}=0(?:;|$)`), `calculated-alarms ${key}`);
  };
  const assertBusinessHealth = snapshot => {
    assertCalculatedAlarms(snapshot);
    for (const name of ["history-batches", "alarm-pipeline", "calculations", "calculation-history"]) {
      const check = snapshot.checks.find(item => item.name === name);
      assert.ok(check, `${name} health evidence`);
      assert.equal(check.status, "ok", `${name}: ${check.detail}`);
      assert.match(check.detail, /(?:^|; )rejected=0(?:;|$)/, `${name} cannot discard mixed workload`);
      if (name === "alarm-pipeline" || name === "history-batches")
        assert.match(check.detail, /(?:^|; )failures=0(?:;|$)/, `${name} has no storage failures in this fixed acceptance`);
      if (name === "calculation-history") {
        const stats = JSON.parse(check.detail.slice(check.detail.indexOf("; stats=") + 8));
        assert.equal(stats.durableStatusKnown, true, "calculated history SQL inbox is observable");
        for (const field of ["rejected", "failedCycles"]) assert.equal(stats[field], "0", `calculated history ${field}`);
        for (const [field, bound] of [["ramPending", 256], ["ramBytes", 16 * 1024 * 1024],
          ["durablePending", 4096], ["durableBytes", 64 * 1024 * 1024]]) {
          assert.match(stats[field], /^(0|[1-9][0-9]*)$/);
          assert.ok(BigInt(stats[field]) <= BigInt(bound), `calculated history ${field} retains original budget`);
        }
      }
    }
    for (const name of ["raw-observation-transport", "realtime-storage", "point-checkpoints",
      "event-history-recovery", "alarm-event-recovery"]) {
      const check = snapshot.checks.find(item => item.name === name);
      assert.ok(check, `${name} health evidence`);
      assert.equal(check.status, "ok", `${name}: ${check.detail}`);
      if (name === "raw-observation-transport") {
        const stats = JSON.parse(check.detail);
        for (const key of ["failures", "overflows", "deferredGroups"])
          assert.equal(stats[key], "0", `${name} ${key}`);
      } else if (name.endsWith("-recovery")) {
        assert.match(check.detail, /(?:^|; )failureCount=0(?:;|$)/);
      } else if (name === "point-checkpoints") {
        assert.match(check.detail, /(?:^|; )failures=0(?:;|$)/);
        assert.match(check.detail, /(?:^|; )rejected=0(?:;|$)/);
      }
    }
  };
  const keepActive = async () => {
    if (Date.now() - lastActivity < 30000) return;
    for (const client of [context, ...readers.map(reader => reader.context)])
      await get("/api/v1/auth/me", client);
    lastActivity = Date.now();
  };
  const sample = async (name, live) => {
    const runtime = await control("aux-runtime-status");
    assertSource(runtime.source); assertResources(runtime);
    const item = {phase: name, at: new Date().toISOString(), runtime, mysql: await mysqlCounters()};
    if (live) {await keepActive(); item.health = await health();
      item.point = await readPoint(); item.raw = await rawHead();}
    evidence.windows.push(item); save();
    if (live && mode !== "overflow") assertBusinessHealth(item.health);
    return item;
  };
  const waitPhase = async (name, seconds, live) => {
    phase(name);
    const start = Date.now(); let nextSample = 0, nextLog = 0;
    while (Date.now() - start < seconds * 1000) {
      if (Date.now() - start >= nextSample) {
        const sampled = await sample(name, live); nextSample += 5000;
        if (process.env.POWERCOMMSCADA_LOOP_AUX_PRESSURE_PROBE === "1" && name === "online mixed steady load") {
          // Autocommit can release the lock before a SELECT expression sleeps.
          // Wait in a separate statement inside the same disposable transaction.
          const probes = evidence.pressureProbe ??= {};
          for (const [key, after, holdMilliseconds, query] of [
            ["renewal", 5000, 2500, renewalProbe],
            ["retention", 15000, 2300, guardProbe], ["alarm", 30000, 3200, alarmProbe]]) {
            if (probes[key] || Date.now() - start < after) continue;
            const probe = probes[key] = {startedAt: Date.now(), holdMilliseconds};
            // Requesting several rule locks while a real alarm is committing
            // can deadlock the probe itself. Never wait with a partial set.
            // A busy NOWAIT read exits mysql before SLEEP and rolls back.
            const acquire = async () => {
              for (let attempt = 1; ; ++attempt) {
                probe.attempts = attempt;
                try { return await sql(query, 8000); }
                catch (error) {
                  if (query !== alarmProbe || attempt >= 20 || !/ERROR 3572\b/.test(error.stderr || "")) throw error;
                  await delay(40);
                }
              }
            };
            const [rows] = await Promise.all([acquire(), (async () => {
              if (key !== "renewal") return;
              // Deliberately block one real activity write. Point reads must
              // still verify current roles without extending these sessions.
              await delay(200);
              probe.renewalStartedAt = Date.now();
              await get("/api/v1/auth/me");
              probe.renewalFinishedAt = Date.now();
            })()]);
            probe.finishedAt = Date.now();
            if (key === "renewal")
              assert.ok(probe.renewalFinishedAt - probe.renewalStartedAt >= 1500, "session renewal actually delayed");
            assert.deepEqual(rows.pop(), {interrupted: 0});
            assert.ok(rows.length > 0 && rows.every(row => row.locked === 1));
            save();
            break;
          }
        }
        if (Date.now() - start >= nextLog) {
          console.log(`Auxiliary mixed ${name}: ${Math.floor((Date.now() - start) / 1000)}/${seconds}s, source=${sampled.runtime.source.completed}, pendingRaw=${sampled.runtime.observations.pendingSequenceSpan}`);
          nextLog += 30000;
        }
        if (mode !== "overflow") {
          const stream = localStream(sampled.runtime);
          assert.ok(stream?.captureOpen, "same original capture remains open");
          assert.equal(stream.recordSchemaVersion, 1, "4096 logical-point scene retains schema1 capture");
        }
      }
      await delay(Math.min(1000, Math.max(1, seconds * 1000 - (Date.now() - start))));
    }
    return {startedAt: new Date(start).toISOString(), stoppedAt: new Date().toISOString(),
      actualMilliseconds: Date.now() - start};
  };

  const showData = async reader => {
    const target = reader.page;
    const {openRuntimePointTable} = require("./runtime_point_views.cjs");
    // The capacity profile contains a point catalog but no auxiliary equipment
    // directory. Enter realtime via the shared navigation in engineering.
    await target.goto(origin + "/engineering");
    await enterRestoredWorkspace(target, "/engineering");
    // The static workspace template has aria-selected=true before the
    // controller moves the tab to the shared navigation and applies the route.
    // Waiting only for visibility can skip the actual navigation click.
    await target.locator('#realtime-navigation-tab-slot #ops-tab-realtime[aria-selected="false"]').waitFor();
    // Without a source file, the catalog sorts by point ID. The first
    // generated ID is on page one, while the seed ID "loop-point" is last.
    await openRuntimePointTable(target, manifest.physicalPoints[1].name);
    const panel = target.locator("#data-browser-root");
    const search = panel.getByRole("searchbox", {name:"搜索点名", exact:true});
    await search.fill(manifest.browserSearches[reader.index]);
    await search.press("Enter");
    await until(() => panel.locator('tbody tr[aria-label$="，当前有效"]').count(),
      count => count === 32, "32 actual current rendered readings", 30000);
    assert.equal(await target.evaluate(() => document.visibilityState), "visible");
    const wanted = manifest.browserPointSets[reader.index].map(ref => ref.pointId).sort();
    await until(() => reader.sockets.filter(socket => !socket.closed && socket.references.length === 32
      && JSON.stringify(socket.references.map(ref => ref.pointId).sort()) === JSON.stringify(wanted)
      && socket.frames > 0).length, count => count === 1, "one current authenticated 32-point page socket", 30000);
  };
  // Observe the native objects without changing requests, messages, close
  // arguments or the product's retry policy. Only bounded summaries leave the
  // page; point-value frames are never retained by this observer.
  const installReaderObservation = () => {
    const maximumCatalogs = 512, maximumSockets = 128, maximumChanges = 256;
    const state = {documentId: `${Date.now()}:${performance.timeOrigin}`, catalogs: [], sockets: [],
      overflow: false, observerErrors: [], maximumCatalogCloseDelayMilliseconds: 2000};
    window.__auxTransport = state;
    const latestCatalogs = new Map(), socketRecords = new WeakMap();
    const scope = references => JSON.stringify(references.map(ref => [ref.nodeId, ref.pointId]).sort());
    const error = code => {if (state.observerErrors.length < 16) state.observerErrors.push(code); else state.overflow = true;};
    const referencesFor = body => (body.points || []).filter(point => point.canReadRealtime
      && point.sourceStatus === "active" && point.sources?.filter(source => source.enabled).length === 1)
      .map(point => ({nodeId: point.sources.find(source => source.enabled).nodeId, pointId: point.pointId}));
    const catalogScope = body => JSON.stringify({projectId: body.projectId, activeRevisionId: body.activeRevisionId,
      purpose: body.purpose, points: (body.points || []).map(point => ({pointId: point.pointId,
        metadataRevisionId: point.metadataRevisionId, sourceStatus: point.sourceStatus,
        canReadRealtime: point.canReadRealtime, canReadHistory: point.canReadHistory, sources: point.sources}))});
    const changes = (previous, current) => {
      if (!previous) return ["initial"];
      const result = [];
      for (const key of new Set([...Object.keys(previous), ...Object.keys(current)])) {
        if (key !== "points" && JSON.stringify(previous[key]) !== JSON.stringify(current[key])) result.push(key);
      }
      const oldPoints = new Map((previous.points || []).map(point => [point.pointId, point]));
      const newPoints = new Map((current.points || []).map(point => [point.pointId, point]));
      for (const id of new Set([...oldPoints.keys(), ...newPoints.keys()])) {
        const before = oldPoints.get(id), after = newPoints.get(id);
        if (!before || !after) result.push(`points.${id}`);
        else for (const field of new Set([...Object.keys(before), ...Object.keys(after)]))
          if (JSON.stringify(before[field]) !== JSON.stringify(after[field])) result.push(`points.${id}.${field}`);
        if (result.length > maximumChanges) {state.overflow = true;return result.slice(0, maximumChanges);}
      }
      return result;
    };
    const observeCatalog = async (key, status, body) => {
      if (state.catalogs.length >= maximumCatalogs) {state.overflow = true;return;}
      const previous = latestCatalogs.get(key), bytes = JSON.stringify(body);
      const sha256 = async text => Array.from(new Uint8Array(await crypto.subtle.digest(
        "SHA-256", new TextEncoder().encode(text))), byte => byte.toString(16).padStart(2, "0")).join("");
      const [bodySha256, scopeKey] = await Promise.all([sha256(bytes), sha256(catalogScope(body))]);
      const item = {id: state.catalogs.length + 1, at: Date.now(), key, status,
        projectId: body.projectId || null, activeRevisionId: body.activeRevisionId || null,
        referencesKey: scope(referencesFor(body)), scopeKey, bodySha256,
        previousId: previous?.item.id || null, changed: !!previous && previous.bytes !== bytes,
        changedFields: changes(previous?.body, body)};
      state.catalogs.push(item);
      if (latestCatalogs.size >= 16 && !latestCatalogs.has(key)) {state.overflow = true;return;}
      // Keep only the latest parsed catalog for exact comparison. The full
      // catalog, including metadata, is excluded from exported evidence.
      latestCatalogs.set(key, {item, bytes, body});
    };
    const nativeFetch = window.fetch;
    window.fetch = async function(...args) {
      const address = args[0] instanceof Request ? args[0].url : String(args[0]);
      const url = new URL(address, location.href);
      const observed = url.pathname === "/api/v1/runtime/catalog/points";
      const response = await Reflect.apply(nativeFetch, this, args);
      if (observed) {
        const nativeJson = response.json.bind(response);
        response.json = async function() {
          const body = await nativeJson();
          try {await observeCatalog(url.pathname + url.search, response.status, body);}
          catch {error("catalog_observation_failed");}
          return body;
        };
      }
      return response;
    };
    const NativeSocket = window.WebSocket;
    window.WebSocket = class ObservedSocket extends NativeSocket {
      constructor(...args) {
        super(...args);
        const url = new URL(String(args[0]), location.href);
        if (url.pathname !== "/api/v1/realtime/points/set/subscribe") return;
        if (state.sockets.length >= maximumSockets) {state.overflow = true;return;}
        let references;
        try {references = JSON.parse(url.searchParams.get("points"));if (!Array.isArray(references)) throw new Error();}
        catch {error("socket_references_invalid");return;}
        const referencesKey = scope(references), projectId = url.searchParams.get("projectId");
        const catalog = [...latestCatalogs.values()].map(value => value.item).filter(item =>
          item.status === 200 && item.projectId === projectId && item.referencesKey === referencesKey)
          .sort((left, right) => left.id - right.id).at(-1);
        const item = {id: state.sockets.length + 1, projectId, references, referencesKey,
          catalogId: catalog?.id || null, catalogKey: catalog?.key || null, scopeKey: catalog?.scopeKey || null,
          activeRevisionId: catalog?.activeRevisionId || null, createdAt: Date.now(), openedAt: null,
          frames: 0, pointStateFrames: 0, firstPointStateAt: null, firstCurrentAt: null, lastPointStateAt: null,
          resyncRequired: 0, invalidFrames: 0, socketErrors: 0, clientCloseCalls: 0,
          clientClosedAt: null, closeCatalogId: null, closedAt: null, closeCode: null, wasClean: null};
        state.sockets.push(item);socketRecords.set(this, item);
        this.addEventListener("open", () => {item.openedAt = Date.now();});
        this.addEventListener("error", () => {++item.socketErrors;});
        this.addEventListener("close", event => {item.closedAt = Date.now();item.closeCode = event.code;item.wasClean = event.wasClean;});
        this.addEventListener("message", event => {
          const arrivedAt = Date.now();
          ++item.frames;
          try {
            if (typeof event.data !== "string" || event.data.length > 525312) throw new Error();
            const message = JSON.parse(event.data);
            if (message.schemaVersion !== 1) throw new Error();
            if (message.messageType === "ResyncRequired") {++item.resyncRequired;return;}
            if (message.messageType !== "PointStates" || message.states?.schemaVersion !== 1
                || message.states.projectId !== projectId || !Array.isArray(message.states.points)
                || message.states.points.length !== references.length
                || scope(message.states.points) !== referencesKey
                || message.states.points.some(point => point.state && (point.state.projectId !== projectId
                  || point.state.nodeId !== point.nodeId || point.state.point?.pointId !== point.pointId
                  || point.state.configRevision !== item.activeRevisionId))) throw new Error();
            ++item.pointStateFrames;item.lastPointStateAt = Date.now();
            item.firstPointStateAt ??= item.lastPointStateAt;
            // Require one complete, trusted frame. A successful GET, partial
            // updates or an old page's cached values cannot establish recovery.
            let currentStream = null;
            if (item.activeRevisionId && message.states.points.every(point => {
              const quality = point.state?.point?.quality;
              return point.availability === "current" && point.state?.availability === "current"
                && quality?.validity === "good" && quality.freshness === "fresh"
                && quality.test === false && quality.substituted === false;
            })) {
              const streamId = message.states.points[0].state.streamId;
              if (!streamId || message.states.points.some(point => point.state.streamId !== streamId)) throw new Error();
              item.firstCurrentAt ??= item.lastPointStateAt;
              item.firstCurrentStreamId ??= streamId;
              // The other client may still be restoring before our DOM window starts.
              if (item.lastCurrentStreamId && item.lastCurrentStreamId !== streamId) {
                item.streamChanges = (item.streamChanges || 0) + 1;
                item.beforeChangeAt ??= item.lastCurrentAt;
                item.firstChangedAt ??= arrivedAt;
              }
              item.lastCurrentAt = arrivedAt;
              item.lastCurrentStreamId = streamId;
              currentStream = streamId;
            }
            // Reuse the validated frame. Timing diagnostics must never affect
            // current/invalid frame counts or dispatch another request.
            const render = window.__auxRender;
            try {render?.onFrame?.(item, message.states.points, arrivedAt, currentStream);}
            catch {++render.deliveryErrors;}
          } catch {++item.invalidFrames;}
        });
      }
      close(...args) {
        const item = socketRecords.get(this);
        if (item) {
          ++item.clientCloseCalls;
          item.clientClosedAt ??= Date.now();
          const catalog = latestCatalogs.get(item.catalogKey)?.item;
          if (catalog?.changed && catalog.status === 200 && catalog.id > item.catalogId
              && catalog.scopeKey === item.scopeKey && catalog.referencesKey === item.referencesKey
              && item.clientClosedAt >= catalog.at
              && item.clientClosedAt - catalog.at <= state.maximumCatalogCloseDelayMilliseconds)
            item.closeCatalogId = catalog.id;
        }
        return Reflect.apply(NativeSocket.prototype.close, this, args);
      }
    };
  };
  const captureReader = async (reader, stop = false, expectedPerPoint = null) => {
    const captured = await reader.page.evaluate(({stop, expectedPerPoint}) => {
      const state = window.__auxRender;
      if (stop && state) {
        state.observer?.disconnect();
        state.onFrame = null;
      }
      return {at: Date.now(), path: location.pathname,
        realtimeSelected: document.querySelector("#ops-tab-realtime")?.getAttribute("aria-selected") ?? null,
        transport: window.__auxTransport || null,
        dom: state ? {startMilliseconds: state.startMilliseconds, samples: state.samples,
          latest: Object.fromEntries(Object.entries(state.latest).map(([point, value]) => [point, String(value)])),
          negative: state.negative, overflow: state.overflow, duplicateOrOlder: state.duplicateOrOlder,
          pageAlerts: state.pageAlerts,
          visible: document.visibilityState, elapsedMilliseconds: Date.now() - state.startMilliseconds,
          delivery: stop ? state.deliverySummary(expectedPerPoint) : undefined} : null};
    }, {stop, expectedPerPoint});
    reader.lastCapture = captured;
    return captured;
  };
  const saveReaderEvidence = () => {
    evidence.readerSockets = readers.map(reader => ({client: reader.index, sockets: reader.sockets,
      pageErrors: reader.errors, requestErrors: reader.requestErrors, overflow: reader.overflow,
      renderStart: reader.renderStart || null, latestObservation: reader.lastCapture || null,
      captureFailure: reader.captureFailure || null}));
  };
  const matchingSockets = reader => {
    const wanted = manifest.browserPointSets[reader.index].map(point => point.pointId).sort();
    return reader.sockets.filter(socket => !socket.closed && socket.references.length === 32
      && JSON.stringify(socket.references.map(point => point.pointId).sort()) === JSON.stringify(wanted));
  };
  const startRender = async (reader, recoveryStarted = null) => {
    const sockets = matchingSockets(reader);
    assert.equal(sockets.length, 1, "one actual 32-point subscription at measurement start");
    reader.renderSocket = sockets[0]; reader.renderStartFrames = sockets[0].frames;
    reader.renderRequestErrorStart = reader.requestErrors.length;
    const pointNames = Object.fromEntries(manifest.browserPointSets[reader.index].map(reference => {
      const point = manifest.physicalPoints.find(item => item.pointId === reference.pointId);
      return [point.name, point.pointId];
    }));
    assert.equal(Object.keys(pointNames).length, 32);
    const wanted = JSON.stringify(manifest.browserPointSets[reader.index].map(ref => [ref.nodeId, ref.pointId]).sort());
    await reader.page.evaluate(installRenderObservation, {pointNames, wanted,
      projectId: manifest.projectId, revisionId: manifest.revisionId,
      recovery: recoveryStarted === null ? null : {started: recoveryStarted,
        ...evidence.recoveryTiming.clients[reader.index]}});
    reader.renderStart = await captureReader(reader);
    const transport = reader.renderStart.transport;
    assert.ok(transport && !transport.overflow && !reader.overflow, "bounded native transport observation installed");
    const active = transport.sockets.filter(item => !item.closedAt && item.referencesKey === wanted);
    assert.equal(active.length, 1, "one native current subscription at measurement start");
    assert.ok(active[0].catalogId && active[0].pointStateFrames > 0, "subscription has catalog and live confirmation");
    reader.renderNativeSocketId = active[0].id;
  };
  const finishRender = async (reader, name, expectedSeconds) => {
    // Capture and save before any assertion so a failing phase retains its DOM
    // samples, catalog changes, close causes and every socket generation.
    const captured = await captureReader(reader, true, Math.floor(expectedSeconds)), result = captured.dom;
    const transport = captured.transport, start = reader.renderStart;
    const wanted = JSON.stringify(manifest.browserPointSets[reader.index].map(ref => [ref.nodeId, ref.pointId]).sort());
    const generations = transport?.sockets.filter(item => item.id === reader.renderNativeSocketId
      || item.createdAt >= start.at) || [];
    const socketEvidence = {documentId: transport?.documentId, referencesKey: wanted,
      startSocketId: reader.renderNativeSocketId, startFrames: reader.renderStartFrames,
      generations, directoryRenewals: [], uninterruptedDomWindow: true,
      catalogs: transport?.catalogs.filter(item => item.key === generations[0]?.catalogKey) || []};
    const sorted = (result?.samples || []).slice().sort((a, b) => a - b);
    const expected = Math.floor(expectedSeconds) * 32;
    const denominator = Math.max(expected, sorted.length);
    const p95 = sorted[Math.max(0, Math.ceil(denominator * .95) - 1)] ?? null;
    evidence.browser.push({client: reader.index, phase: name, expectedSamples: expected,
      observedSamples: sorted.length, missingSamples: Math.max(0, expected - sorted.length),
      p95Milliseconds: p95, maximumMilliseconds: sorted.at(-1), negative: result?.negative,
      method: "Forward receive UTC -> actual 32-row DOM receive-time mutation; each point's received time strictly increases across proved catalog renewals; missing rows count in slow tail",
      duplicateOrOlderDomReads: result?.duplicateOrOlder, socket: socketEvidence,
      delivery: result?.delivery,
      latenciesMilliseconds: result?.samples || []});
    saveReaderEvidence();save();
    assert.ok(result && transport, "DOM and native transport evidence available");
    assert.equal(transport.documentId, start.transport.documentId, "measured page was not replaced");
    assert.equal(transport.overflow, false);assert.equal(reader.overflow, false);
    assert.deepEqual(transport.observerErrors, []);
    assert.equal(reader.requestErrors.length, reader.renderRequestErrorStart, "no network request failures during measured phase");
    assert.deepEqual(reader.errors, []);
    assert.equal(result.visible, "visible"); assert.equal(result.negative, 0); assert.equal(result.overflow, false);
    assert.deepEqual(result.pageAlerts, [], "product did not report invalid payloads or failed synchronization");
    const sockets = matchingSockets(reader);
    assert.equal(sockets.length, 1, "one actual 32-point subscription at measurement end");
    assert.ok(generations.length > 0);
    const initial = start.transport.sockets.find(item => item.id === reader.renderNativeSocketId);
    for (const item of generations) {
      assert.equal(item.projectId, manifest.projectId);assert.equal(item.referencesKey, wanted, "subscription scope cannot change");
      assert.equal(item.scopeKey, initial.scopeKey, "catalog revision, bindings and authorization scope cannot change");
      assert.equal(item.resyncRequired, 0, "ResyncRequired is not a catalog renewal");
      assert.equal(item.invalidFrames, 0);assert.equal(item.socketErrors, 0);
      assert.ok(item.pointStateFrames > 0, "each measured generation received real PointStates");
    }
    const catalogs = transport.catalogs.filter(item => item.key === initial.catalogKey && item.at >= start.at);
    for (const item of catalogs) {
      assert.equal(item.status, 200, "catalog polling succeeded");
      assert.equal(item.scopeKey, initial.scopeKey, "catalog polling preserved measured scope");
    }
    const claimed = new Set();
    for (let index = 0; index < generations.length - 1; ++index) {
      const previous = generations[index], next = generations[index + 1];
      const catalog = transport.catalogs.find(item => item.id === previous.closeCatalogId);
      assert.ok(previous.closedAt && previous.clientClosedAt && previous.wasClean
        && [1000, 1005].includes(previous.closeCode), "generation ended by a clean native client close");
      assert.equal(previous.clientCloseCalls, 1, "one explicit client close per catalog renewal");
      assert.ok(catalog?.changed && catalog.previousId && catalog.changedFields.length > 0
        && catalog.id > previous.catalogId && !claimed.has(catalog.id), "every close has its own exact changed-catalog evidence");
      assert.equal(catalog.scopeKey, initial.scopeKey);
      assert.ok(previous.clientClosedAt >= catalog.at
        && previous.clientClosedAt - catalog.at <= transport.maximumCatalogCloseDelayMilliseconds);
      assert.equal(next.catalogId, catalog.id, "replacement consumed the catalog that closed its predecessor");
      assert.ok(next.createdAt >= previous.clientClosedAt
        && next.createdAt - previous.clientClosedAt <= transport.maximumCatalogCloseDelayMilliseconds,
      "replacement immediately follows the proved catalog change");
      claimed.add(catalog.id);
      socketEvidence.directoryRenewals.push({fromSocketId: previous.id, toSocketId: next.id,
        catalogId: catalog.id, catalogSha256: catalog.bodySha256,
        previousCatalogSha256: transport.catalogs.find(item => item.id === catalog.previousId)?.bodySha256,
        changedFields: catalog.changedFields,
        clientClosedAt: previous.clientClosedAt, replacementCreatedAt: next.createdAt,
        lastToFirstFrameMilliseconds: next.firstPointStateAt - previous.lastPointStateAt});
    }
    const current = generations.at(-1);
    assert.equal(current.closedAt, null);assert.equal(current.clientCloseCalls, 0);
    if (name === "recovery") {
      assert.equal(current.lastCurrentStreamId, evidence.liveCatchup.businessBoundary.pointStreamId,
        "browser received trusted readings on the durable business stream");
      evidence.recoveryTiming.clients[reader.index].businessStreamId = current.lastCurrentStreamId;
    }
    assert.ok(generations.reduce((sum, item) => sum + item.pointStateFrames, 0) > initial.pointStateFrames,
      "actual page subscriptions received new PointStates during the original window");
    for (const item of reader.sockets.filter(item => item === reader.renderSocket || item.createdAt >= start.at))
      assert.deepEqual(item.errors, [], "Playwright observed no socket errors");
    saveReaderEvidence();save();
    assert.ok(p95 !== null && p95 <= targets.limits.browserP95Milliseconds,
      `client ${reader.index} ${name} browser p95 ${p95}`);
  };
  const makeReader = async index => {
    const client = await browser.newContext({ignoreHTTPSErrors: true, viewport: {width: 1600, height: 1000}});
    const target = await client.newPage();
    const reader = {index, context: client, page: target, sockets: [], errors: [], requestErrors: [], overflow: false}; readers.push(reader);
    await target.addInitScript(installReaderObservation);
    const boundedError = (list, value) => {if (list.length < 128) list.push(value);else reader.overflow = true;};
    target.on("pageerror", error => boundedError(reader.errors, error.message));
    target.on("requestfailed", request => {
      const url = new URL(request.url());
      if (["/api/v1/runtime/catalog/points", "/api/v1/realtime/points/set"].includes(url.pathname))
        boundedError(reader.requestErrors, {at: Date.now(), path: url.pathname, error: request.failure()?.errorText || "request_failed"});
    });
    target.on("websocket", socket => {
      const url = new URL(socket.url());
      if (url.pathname !== "/api/v1/realtime/points/set/subscribe") return;
      if (reader.sockets.length >= 128) {reader.overflow = true;return;}
      const item = {references: JSON.parse(url.searchParams.get("points")), createdAt: Date.now(),
        frames: 0, closed: false, closedAt: null, errors: []};
      reader.sockets.push(item);
      socket.on("framereceived", () => ++item.frames);
      socket.on("socketerror", error => boundedError(item.errors, String(error)));
      socket.on("close", () => {item.closed = true;item.closedAt = Date.now();});
    });
    await target.goto(origin + "/login");
    await target.locator("#username").fill("admin"); await target.locator("#password").fill(loginPassword);
    const response = target.waitForResponse(item => new URL(item.url()).pathname === "/api/v1/auth/login"
      && item.request().method() === "POST");
    await target.locator("#login-button").click();
    const loggedIn = await response; assert.equal(loggedIn.status(), 200);
    await enterRestoredWorkspace(target, "/ops"); await showData(reader); return reader;
  };
  const restoreReaders = async (started, deadline) => {
    const timing = evidence.recoveryTiming;
    await Promise.all(readers.map(async reader => {
      await reader.page.goto(origin + "/ops");
      await enterRestoredWorkspace(reader.page, "/ops"); await showData(reader);
      const wanted = JSON.stringify(manifest.browserPointSets[reader.index].map(ref => [ref.nodeId, ref.pointId]).sort());
      const frame = await until(async () => {
        const {transport} = await captureReader(reader);
        const active = transport.sockets.filter(item => !item.closedAt && item.referencesKey === wanted);
        return active.length === 1 ? active[0] : null;
      }, item => item?.catalogId && item.projectId === manifest.projectId
        && item.activeRevisionId === manifest.revisionId && item.createdAt >= started
        && item.firstCurrentAt >= item.createdAt && !item.invalidFrames && !item.resyncRequired,
      "complete current recovery frame matching the published point set", Math.max(1, deadline - Date.now()));
      timing.clients[reader.index] = {client: reader.index, socketId: frame.id, points: frame.references.length,
        activeRevisionId: frame.activeRevisionId, pointStreamId: frame.firstCurrentStreamId,
        currentMilliseconds: frame.firstCurrentAt - started};
      assert.notEqual(frame.firstCurrentStreamId, evidence.beforeOutage.point.streamId);
      save();
    }));
    assert.equal(timing.clients.filter(Boolean).length, targets.browserClients);
    timing.bothCurrentMilliseconds = Math.max(...timing.clients.map(item => item.currentMilliseconds));
    timing.targetMet = timing.bothCurrentMilliseconds <= timing.targetMilliseconds;
    save();
  };

  try {
    save(); phase("configure unpublished mixed draft");
    evidence.mysqlConfiguration = (await sql(`SELECT JSON_OBJECTAGG(variable_name,variable_value)
      FROM performance_schema.global_variables WHERE variable_name IN (
        'version','log_bin','max_allowed_packet','innodb_flush_log_at_trx_commit','sync_binlog',
        'innodb_buffer_pool_size','innodb_page_size','innodb_redo_log_capacity',
        'innodb_io_capacity','innodb_io_capacity_max','innodb_flushing_avg_loops',
        'innodb_adaptive_flushing','innodb_adaptive_flushing_lwm','innodb_flush_sync',
        'innodb_max_dirty_pages_pct','innodb_max_dirty_pages_pct_lwm',
        'innodb_flush_method','innodb_use_fdatasync','innodb_doublewrite')`))[0];
    assert.equal(evidence.mysqlConfiguration.innodb_flush_log_at_trx_commit, "1", "durable raw ACK uses fully durable InnoDB commits");
    evidence.mysqlProfile = process.env.POWERCOMMSCADA_LOOP_MYSQL_PROFILE || "stock";
    const expectedSettings = JSON.parse(process.env.POWERCOMMSCADA_LOOP_MYSQL_EXPECTED || "{}");
    save();
    for (const [name, expected] of Object.entries(expectedSettings)) {
      const actual = evidence.mysqlConfiguration[name];
      assert.ok(typeof actual === "string" && actual.length, `missing MySQL setting ${name}`);
      if (/^\d+$/.test(expected)) assert.equal(Number(actual), Number(expected), name);
      else assert.equal(actual, expected, name);
    }
    evidence.mysqlInitialCounters = await mysqlCounters();
    manifest = await require("./auxiliary_mixed_setup.cjs").setup({context, origin, login, createdPoint});
    evidence.configuration = {logicalPoints: 4096, physicalPoints: manifest.physicalPoints.length,
      calculatedPoints: manifest.calculatedPointIds, historyPointIds: manifest.historyPointIds,
      calculatedHistoryPointIds: manifest.calculatedHistoryPointIds, rules: manifest.rules,
      configuration: manifest.configuration, calculationReceipt: manifest.calculationReceipt}; save();
    phase("seed simulator and explicitly publish");
    await control("capacity-start", {seconds: 2});
    await until(() => control("capacity-status"), source => !source.running && source.pending === 0,
      "real simulator seed completed", 10000);
    const publicationId = "auxiliary-mixed-publication";
    evidence.publicationReceipt = await publish(publicationId);
    await until(() => readPublication(publicationId), value => value === "completed", "mixed publication completed", 60000);
    await until(status, value => value.clients === 1, "one source collector", 30000);
    await until(() => readPoint(manifest.physicalPointIds.at(-1)), value => value.availability === "current",
      "complete 4080-input trusted snapshot", 45000);
    // A first-activation session starts without an applied revision. Renew
    // before sampling so both peers negotiate the published capture stream.
    // Let the first snapshot and its alarm checkpoint finish before
    // disconnecting the collector. A disconnect invalidates an in-flight anchor.
    let idleSamples = 0;
    await until(async () => {
      const alarms = await get("/api/v1/alarms/states?projectId=default-project", context, true);
      const pipeline = (await health()).checks.find(check => check.name === "alarm-pipeline");
      if (alarms?.states.length !== targets.alarmRules
          || !alarms.states.every(row => row.state.synchronized && !row.state.indeterminate)
          || !/(?:^|; )pending=0(?:;|$)/.test(pipeline?.detail)) {
        idleSamples = 0;
        return false;
      }
      assert.equal(pipeline.status, "ok", pipeline.detail);
      return ++idleSamples >= 3;
    }, Boolean, "initial alarm states synchronized and checkpoint drained", 30000);
    await control("forward-stop");
    await until(status, value => value.clients === 0, "collector stopped before capture", 15000);
    await control("forward-start");
    await until(status, value => value.clients === 1, "one source collector after restart", 30000);
    await until(() => readPoint(manifest.physicalPointIds.at(-1)), value => value.availability === "current",
      "trusted snapshot after capture negotiation", 45000);
    const ready = await until(async () => {
      const runtime = await control("aux-runtime-status");
      if (!runtime.observations.available) return null;
      const active = runtime.observations.databases.flatMap(db => db.streams).filter(row => row.captureOpen);
      if (active.length !== 1 || runtime.observations.pendingSequenceSpan !== "0") return null;
      const page = await boundaries();
      return page?.boundaries.some(row => row.streamId === active[0].streamId && row.rawPrefixPersisted
        && !row.captureClosed) ? {runtime, stream: active[0], boundaries: page} : null;
    }, Boolean, "same raw capture has a durable initial boundary and no queued prefix", 60000);
    rawStream = ready.stream.streamId; baseline = await rawHead();
    assert.ok(baseline && baseline.captureClosed === 0 && baseline.schemaVersion === 1);
    evidence.initial = {raw: baseline, runtime: ready.runtime, boundaries: ready.boundaries,
      point: await readPoint(), events: await until(() => control("event-status"),
        value => value.queued === 0 && value.persisted === value.unique, "initial SOE prefix persisted", 15000)}; save();
    phase("open two independent authenticated 32-point clients");
    await makeReader(0); await makeReader(1);
    for (const reader of readers) assert.equal(await reader.page.evaluate(() => document.visibilityState), "visible");
    for (const reader of readers) await startRender(reader);
    // The original raw baseline is taken after every initial snapshot/cursor
    // handshake. UI queries cannot change its source count.
    baseline = await rawHead(); evidence.initial.raw = baseline;
    evidence.mysqlStatementsBeforeLoad = await mysqlStatementTimings();
    evidence.mysqlRowLocksBeforeLoad = (await sql("SELECT JSON_OBJECTAGG(variable_name,variable_value) FROM performance_schema.global_status WHERE variable_name IN ('Innodb_row_lock_time','Innodb_row_lock_waits','Innodb_row_lock_time_max')"))[0];
    measurementStart = Date.now();
    const total = profile.onlineSeconds + profile.offlineSeconds + profile.recoverySeconds + 90;
    assert.ok(total <= 3600); await control("capacity-start", {seconds: total});
    evidence.online = await waitPhase("online mixed steady load", profile.onlineSeconds, true);
    if (process.env.POWERCOMMSCADA_LOOP_AUX_PRESSURE_PROBE === "1")
      assert.ok(evidence.pressureProbe?.renewal?.finishedAt && evidence.pressureProbe?.retention?.finishedAt
        && evidence.pressureProbe?.alarm?.finishedAt);
    for (const reader of readers) await finishRender(reader, "online", profile.onlineSeconds);
    evidence.beforeOutage = await sample("before outage", true);
    assertBusinessHealth(evidence.beforeOutage.health);
    // An empty writer can be healthy even when a project-wide switch has
    // filtered every policy. Require actual work before measuring a restart.
    const onlineDetail = name => evidence.beforeOutage.health.checks.find(check => check.name === name).detail;
    assert.match(onlineDetail("history-batches"), /(?:^|; )samples=[1-9]\d*(?:;|$)/,
      "physical history must be writing before the outage");
    const onlineCalculated = JSON.parse(onlineDetail("calculation-history").split("; stats=")[1]);
    assert.ok(BigInt(onlineCalculated.committed) > 0n, "calculated history must be writing before the outage");
    evidence.onlineAlarmStates = await get("/api/v1/alarms/states?projectId=default-project");
    assert.equal(evidence.onlineAlarmStates.states.length, 32);
    assert.ok(evidence.onlineAlarmStates.states.every(row => row.state.synchronized && !row.state.indeterminate));
    phase("stop only SCADA while source and Forward continue");
    await control("scada-stop-async");
    const stopped = await until(status, value => value.scadaStopped === true,
      "SCADA completed a normal stop without stopping source scheduling", 30000);
    assert.equal(stopped.forwardRunning, true); assert.equal(stopped.clients, 1);
    assert.deepEqual(stopped.commandFrames, []); evidence.stopped = stopped;
    evidence.offlineStartRuntime = await control("aux-runtime-status");
    evidence.offline = await waitPhase("SCADA fully stopped, source continuously offered", profile.offlineSeconds, false);
    assert.ok(evidence.offline.actualMilliseconds >= profile.offlineSeconds * 1000);
    await until(() => control("capacity-status"), source => BigInt(source.completed)
      - BigInt(evidence.offlineStartRuntime.source.completed) >= BigInt(profile.offlineSeconds * targets.sourcePoints),
      "complete frozen source workload while SCADA remains stopped", 5000);
    evidence.beforeRestart = await sample("end of offline interval", false);
    assert.equal((await status()).scadaStopped, true);
    evidence.offlineSourceCompleted = String(BigInt(evidence.beforeRestart.runtime.source.completed)
      - BigInt(evidence.offlineStartRuntime.source.completed));
    const offlineFrontier = localStream(evidence.beforeRestart.runtime).nextSequence;
    phase("restart SCADA and drain while source remains running");
    const recoveryStarted = Date.now(), recoveryDeadline = recoveryStarted + profile.recoverySeconds * 1000;
    const timing = evidence.recoveryTiming = {startedAt: new Date(recoveryStarted).toISOString(),
      httpReadyMilliseconds: null, firstCurrentMilliseconds: null, clients: [], bothCurrentMilliseconds: null,
      targetMilliseconds: 60000, targetMet: null, businessBoundaryObservedMilliseconds: null, completedMilliseconds: null};
    // Sample immediately after each milestone without blocking navigation or
    // delaying the DOM observer. These are bounded later observations, not
    // estimates of backlog interpolated to the frame's receive timestamp.
    const recordBacklog = async key => {
      const startedMilliseconds = Date.now() - recoveryStarted;
      const [runtime, raw] = await Promise.all([control("aux-runtime-status"), rawHead()]);
      const stream = localStream(runtime);
      assertSource(runtime.source);assertResources(runtime);
      assert.ok(runtime.source.running && stream?.captureOpen && raw?.captureClosed === 0
        && raw.streamId === stream.streamId && raw.captureId === baseline.captureId
        && raw.monotonicEpoch === baseline.monotonicEpoch, "same live capture while measuring display recovery");
      const remaining = BigInt(offlineFrontier) - BigInt(raw.nextSequence);
      timing[key] = {startedMilliseconds, sampledMilliseconds: Date.now() - recoveryStarted,
        streamId: stream.streamId, pendingSequenceSpan: runtime.observations.pendingSequenceSpan,
        nextSequence: stream.nextSequence, ackNextSequence: stream.ackNextSequence, rawNextSequence: raw.nextSequence,
        offlineFrontier, offlineRemaining: String(remaining > 0n ? remaining : 0n)};
      save();
    };
    await control("scada-start-async");
    await until(async () => {try {return (await context.request.get(origin + "/api/v1/health", {timeout: 3000})).status();} catch {return 0;}},
      code => code === 200, "SCADA restarted HTTP host", 45000);
    timing.httpReadyMilliseconds = Date.now() - recoveryStarted; save();
    let renderStarted = 0;
    if (mode !== "overflow") {
      let nextBaselineSample = 0;
      const first = await until(async () => {
        if (Date.now() >= nextBaselineSample) {
          await keepActive();
          const current = await sample("waiting for fresh recovery baseline", false);
          current.raw = await rawHead(); current.health = await health(); save();
          assertCalculatedAlarms(current.health);
          assert.equal(current.runtime.source.running, true, "baseline recovery keeps source running");
          assert.ok(localStream(current.runtime)?.captureOpen, "baseline recovery preserves original capture");
          console.log(`Auxiliary mixed baseline recovery: ${(Date.now() - recoveryStarted) / 1000}s/${profile.recoverySeconds}s, pendingRaw=${current.runtime.observations.pendingSequenceSpan}`);
          nextBaselineSample = Date.now() + 5000;
        }
        return readPoint();
      }, value => value.status === 200 && value.availability === "current"
        && value.configRevision === manifest.revisionId, "fresh live point snapshot after outage",
      Math.max(1, recoveryDeadline - Date.now()));
      timing.firstCurrentMilliseconds = Date.now() - recoveryStarted;
      timing.firstCurrentStreamId = first.streamId; save();
      assert.ok(first.streamId && first.streamId !== evidence.beforeOutage.point.streamId);
      const startRendering = async () => {
        for (const reader of readers) await startRender(reader, recoveryStarted);
        renderStarted = Date.now();
      };
      const restoreAndMeasure = async () => {
        await restoreReaders(recoveryStarted, recoveryDeadline);
        await Promise.all([recordBacklog("bothCurrentBacklog"), startRendering()]);
      };
      await Promise.all([recordBacklog("firstCurrentBacklog"), restoreAndMeasure()]);
    }
    assert.ok(Date.now() < recoveryDeadline, "startup and page recovery fit inside the recovery budget");
    phase("continued live load and durable backlog drain");
    let steady = 0, liveEnd, boundary;
    while (Date.now() < recoveryDeadline) {
      const current = await sample("live recovery", true);
      assert.equal(current.runtime.source.running, true, "recovery keeps the source running");
      if (mode === "overflow") {
        if (current.raw?.captureClosed === 1 && current.runtime.observations.pendingSequenceSpan === "0") {
          liveEnd = current; break;
        }
      } else {
        const local = localStream(current.runtime);
        assert.ok(local?.captureOpen, "recovery preserves the same original capture");
        const offlinePrefixPersisted = current.raw?.streamId === rawStream
          && BigInt(current.raw.nextSequence) >= BigInt(offlineFrontier);
        const pending = current.runtime.observations.pendingSequenceSpan;
        if (offlinePrefixPersisted && BigInt(pending) <= BigInt(catchupPendingMaximum)) {
          const observed = await businessBoundary(current.point, offlineFrontier);
          if (observed) timing.businessBoundaryObservedMilliseconds ??= Date.now() - recoveryStarted;
          steady = !observed ? 0 : observed.boundaryId === boundary?.boundaryId ? steady + 1 : 1;
          boundary = observed;
        } else steady = 0;
        if (steady >= catchupSteadySamples && !evidence.liveCatchup) {
          evidence.liveCatchup = {actualCatchupMilliseconds: Date.now() - recoveryStarted,
            offlinePrefixPersisted: true, sourceRunning: true, pendingSequenceSpan: pending,
            steadySamples: steady, pendingMaximum: catchupPendingMaximum, offlineFrontier, businessBoundary: boundary,
            raw: current.raw, at: current.at}; save();
        }
        if (steady >= catchupSteadySamples && Date.now() - renderStarted >= 30000) {
          liveEnd = current; break;
        }
      }
      console.log(`Auxiliary mixed recovery: ${(Date.now() - recoveryStarted) / 1000}s/${profile.recoverySeconds}s, pendingRaw=${current.runtime.observations.pendingSequenceSpan}, stable=${steady}`);
      await delay(Math.min(5000, Math.max(1, recoveryDeadline - Date.now())));
    }
    assert.ok(liveEnd && Date.now() <= recoveryDeadline, "continuous-input catch-up completes within the frozen recovery budget");
    evidence.liveRecoveryEnd = liveEnd;
    evidence.recovery = {startedAt: new Date(recoveryStarted).toISOString(), stoppedAt: new Date().toISOString(),
      actualMilliseconds: Date.now() - recoveryStarted};
    timing.completedMilliseconds = evidence.recovery.actualMilliseconds; save();
    if (mode !== "overflow") {
      assert.ok(evidence.liveCatchup.actualCatchupMilliseconds <= profile.recoverySeconds * 1000);
      assert.ok(BigInt(liveEnd.raw.nextSequence) >= BigInt(offlineFrontier));
      assert.ok(BigInt(liveEnd.runtime.observations.pendingSequenceSpan) <= BigInt(catchupPendingMaximum));
      const renderSeconds = (Date.now() - renderStarted) / 1000;
      for (const reader of readers) await finishRender(reader, "recovery", renderSeconds);
    }
    evidence.durations = {onlineMilliseconds: evidence.online.actualMilliseconds,
      offlineMilliseconds: evidence.offline.actualMilliseconds,
      recoveryMilliseconds: evidence.recovery.actualMilliseconds};
    phase("pause source, prove bounded drain and exact durable conservation");
    await control("capacity-pause");
    evidence.sourcePausedAt = new Date().toISOString();
    const source = await until(() => control("capacity-status"), value => !value.running && value.pending === 0,
      "all offered simulator work completed", 10000); assertSource(source);
    assert.equal(source.offered, source.completed);
    for (const group of source.groups) assert.equal(group.offered, group.completed);
    for (const counters of [source, ...source.groups]) {
      assert.equal(counters.framesOffered, counters.framesAccepted, `${counters.name || "source"} final frames accepted`);
      assert.equal(counters.framesAccepted, counters.framesCompleted, `${counters.name || "source"} final frames completed`);
      assert.equal(counters.framesRejected, "0"); assert.equal(counters.framesErrors, "0");
    }
    evidence.source = source;
    const expectedNext = BigInt(baseline.nextSequence) + BigInt(source.completed);
    const drained = await until(async () => {
      const runtime = await control("aux-runtime-status"); const raw = await rawHead();
      return {runtime, raw};
    }, value => value.runtime.observations.available && value.runtime.observations.pendingSequenceSpan === "0"
      && value.raw && (mode === "overflow" ? value.raw.captureClosed === 1
        : BigInt(value.raw.nextSequence) === expectedNext), "durable raw ACK drains node backlog", 120000);
    evidence.drained = drained; assertResources(drained.runtime);
    evidence.finalInventory = await control("aux-runtime-status", {inventory: true});
    for (const db of evidence.finalInventory.observations.databases) assert.equal(db.retainedRows, "0");
    // encodedBytes has always measured canonical records. Keep that meaning
    // when MySQL stores a framed record. Gaps and fences remain plain JSON.
    const rawSizeFields = "'storedBytes',CAST(COALESCE(SUM(payload_bytes),0) AS CHAR),"
      + "'compressedRecords',CAST(COALESCE(SUM(LEFT(record_bytes,4) IN (0x89524F01,0x89524F02)),0) AS CHAR),"
      + "'encodedBytes',CAST(COALESCE(SUM(CASE WHEN LEFT(record_bytes,4) IN (0x89524F01,0x89524F02) "
      + "THEN CAST(CONV(HEX(SUBSTRING(record_bytes,5,4)),16,10) AS UNSIGNED) ELSE payload_bytes END),0) AS CHAR)";
    const recordRawConservation = async () => {
      const conservation = (await sql("SELECT JSON_OBJECT('count',CAST(COUNT(*) AS CHAR),'first',CAST(MIN(sequence) AS CHAR),"
        + "'last',CAST(MAX(sequence) AS CHAR)," + rawSizeFields + ") FROM recovery_observation_inputs WHERE stream_id=" + sqlId(rawStream)
        + " AND sequence>=" + baseline.nextSequence, 60000))[0];
      assert.ok(BigInt(conservation.compressedRecords) <= BigInt(conservation.count));
      assert.ok(BigInt(conservation.storedBytes) <= BigInt(conservation.encodedBytes));
      evidence.rawConservation = conservation;
      const offlineUnackedStart = localStream(evidence.beforeOutage.runtime).ackNextSequence;
      evidence.offlineUnacknowledgedPrefix = {fromSequence: offlineUnackedStart, throughSequenceExclusive: offlineFrontier,
        ...(await sql("SELECT JSON_OBJECT('count',CAST(COUNT(*) AS CHAR)," + rawSizeFields + ") FROM recovery_observation_inputs WHERE stream_id="
          + sqlId(rawStream) + " AND sequence>=" + offlineUnackedStart + " AND sequence<" + offlineFrontier, 60000))[0]};
      evidence.mysqlFinalCounters = await mysqlCounters();
      assert.equal(conservation.count, String(BigInt(drained.raw.nextSequence) - BigInt(baseline.nextSequence)));
      if (BigInt(conservation.count)) {
        assert.equal(conservation.first, baseline.nextSequence);
        assert.equal(conservation.last, String(BigInt(drained.raw.nextSequence) - 1n));
      }

      return conservation;
    };
    let conservation;
    if (mode === "overflow") {
      conservation = await recordRawConservation();
      const tail = (await sql("SELECT CONVERT(record_bytes USING utf8mb4) FROM recovery_observation_inputs WHERE stream_id="
        + sqlId(rawStream) + " AND sequence=" + String(BigInt(drained.raw.nextSequence) - 1n)))[0];
      assert.equal(tail.kind, "gap"); assert.equal(tail.reason, "capacityExceeded");
      assert.ok(BigInt(conservation.count) < BigInt(source.completed), "overflow is explicit incomplete coverage");
      evidence.overflow = {tail, sourceCompleted: source.completed, retainedAndDelivered: conservation.count,
        captureClosed: true, missingCoverageExplicit: true};
      evidence.finalHealth = await health();
    } else {
      assert.equal(drained.raw.streamId, baseline.streamId);
      assert.equal(drained.raw.captureId, baseline.captureId);
      assert.equal(drained.raw.monotonicEpoch, baseline.monotonicEpoch);
      assert.equal(drained.raw.captureClosed, 0);
      const finalAt = Math.floor(Date.parse(evidence.sourcePausedAt) / 1000);
      const expected = index => {
        const cycle = (BigInt(source.offered) - 1n - BigInt(index)) / 4080n;
        return index >= 3072 && index < 4079 ? 10 + Number(cycle % 1000n) / 4
          : Boolean((index < 32 ? cycle / 10n : cycle) % 2n);
      };
      for (const index of [0, 31, 32, 3071, 3072, 3103, 4078, 4079]) {
        const actual = await control("capacity-expected", {pointIndex: index});
        assert.equal(actual.complete, true); assert.equal(actual.value, expected(index));
      }
      evidence.calculations = [];
      for (const definition of manifest.configuration.definitions) {
        const inputs = definition.inputs.map(input => manifest.physicalPoints.find(point => point.pointId === input.pointId));
        const wanted = (expected(inputs[0].index) + expected(inputs[1].index)) / 2;
        const result = await until(() => get("/api/v1/calculations/point?" + new URLSearchParams({projectId: manifest.projectId,
          pointId: definition.pointId}), context, true), value => value?.availability === "current" && value.value?.value === wanted,
          `current exact ${definition.pointId}`, 30000);
        assert.equal(result.sourceKind, "calculated"); assert.equal(result.configRevision, manifest.revisionId);
        assert.equal(result.sourceTime, null); assert.equal(result.evidence.length, 2); evidence.calculations.push(result);
      }
      let checked = 0;
      for (let from = 0; from < manifest.physicalPoints.length; from += 32) {
        const points = manifest.physicalPoints.slice(from, from + 32);
        const response = await get("/api/v1/realtime/points/set?" + new URLSearchParams({projectId: manifest.projectId,
          points: JSON.stringify(points.map(point => ({nodeId: manifest.nodeId, pointId: point.pointId})))}));
        assert.equal(response.points.length, points.length);
        for (const row of response.points) {
          const point = points.find(point => point.pointId === row.pointId); assert.ok(point);
          assert.equal(row.availability, "current"); assert.equal(row.state.point.value.value, expected(point.index));
          assert.equal(row.state.point.quality.validity, "good"); ++checked;
        }
      }
      evidence.finalPhysicalPointsChecked = checked; assert.equal(checked, 4080);
      evidence.alarmStates = await get("/api/v1/alarms/states?projectId=default-project");
      assert.equal(evidence.alarmStates.states.length, 32);
      for (const row of evidence.alarmStates.states) {
        assert.equal(row.state.synchronized, true); assert.equal(row.state.indeterminate, false);
        const point = manifest.physicalPoints.find(point => point.pointId === row.rule.pointId);
        assert.equal(row.state.active, expected(point.index));
      }
      const counts = await sql("SELECT JSON_OBJECT('source','physical','pointId',point_id,'count',CAST(COUNT(*) AS CHAR)) FROM history_samples WHERE project_id='default-project' GROUP BY point_id UNION ALL SELECT JSON_OBJECT('source','calculated','pointId',point_id,'count',CAST(COUNT(*) AS CHAR)) FROM calculated_history_samples WHERE project_id='default-project' GROUP BY point_id", 60000);
      assert.deepEqual(counts.filter(row => row.source === "physical").map(row => row.pointId).sort(), manifest.historyPointIds.slice().sort());
      assert.deepEqual(counts.filter(row => row.source === "calculated").map(row => row.pointId).sort(), manifest.calculatedHistoryPointIds.slice().sort());
      assert.ok(counts.every(row => BigInt(row.count) > 0n)); evidence.historyCounts = counts;
      evidence.historySamples = [];
      for (const pointId of [...manifest.historyPointIds, ...manifest.calculatedHistoryPointIds]) {
        const query = new URLSearchParams({projectId: manifest.projectId, pointId,
          fromSeconds: String(finalAt - 30), fromNanos: "0", throughSeconds: String(finalAt + 10), throughNanos: "0", limit: "100"});
        const result = await get("/api/v1/history/points?" + query);
        assert.ok(result.samples.length, `${pointId} current-period history`);
        const calculated = manifest.calculatedPointIds.includes(pointId);
        assert.ok(result.samples.every(sample => calculated ? sample.sourceKind === "calculated"
          : sample.sourceKind !== "calculated"), "history retains producer identity");
        const ids = result.samples.map(sample => calculated ? `${sample.executionId}/${sample.sequence}`
          : `${sample.nodeId}/${sample.instanceId}/${sample.streamId}/${sample.sessionEpoch}/${sample.sequence}`);
        assert.equal(new Set(ids).size, ids.length); evidence.historySamples.push({pointId, samples: result.samples});
      }
      evidence.alarmTransitions = await sql("SELECT JSON_OBJECT('ruleId',rule_id,'count',CAST(COUNT(*) AS CHAR),'activated',SUM(JSON_UNQUOTE(JSON_EXTRACT(CONVERT(transition_json USING utf8mb4),'$.transition.kind'))='activated'),'recovered',SUM(JSON_UNQUOTE(JSON_EXTRACT(CONVERT(transition_json USING utf8mb4),'$.transition.kind'))='recovered')) FROM alarm_transitions WHERE project_id='default-project' GROUP BY rule_id", 60000);
      assert.deepEqual(evidence.alarmTransitions.map(row => row.ruleId).sort(), manifest.ruleIds.slice().sort());
      assert.ok(evidence.alarmTransitions.every(row => Number(row.activated) > 0 && Number(row.recovered) > 0),
        "every ordinary rule produces actual online occurrence and recovery history");
      evidence.soe = await until(() => control("event-status"), value => value.persisted === value.unique
        && value.queued === 0 && value.persisted > evidence.initial.events.persisted, "SOE durable IDs and empty node event queue", 30000);
      const eventCount = BigInt(evidence.soe.persisted - evidence.initial.events.persisted);
      const offeredEvents = BigInt(source.groups.find(group => group.name === "soe").completed);
      assert.equal(eventCount, offeredEvents, "one actual CP56 SOE per offered source sample, after initial GI baseline");
      const event = (await sql("SELECT CONVERT(event_bytes USING utf8mb4) FROM event_inputs WHERE project_id='default-project' ORDER BY sequence DESC LIMIT 1"))[0];
      assert.equal(event.pointId, manifest.soePoint.pointId); assert.ok(event.sourceTime && event.receivedTime);
      assert.equal(event.effectiveConfigRevision, manifest.revisionId); evidence.finalSoe = event;
      evidence.finalHealth = await health();
      assertBusinessHealth(evidence.finalHealth);
      for (const name of ["raw-observation-transport", "realtime-storage", "history-batches", "alarm-pipeline",
        "calculations", "calculation-history"]) {
        const check = evidence.finalHealth.checks.find(item => item.name === name); assert.ok(check);
        assert.equal(check.status, "ok", `${name}: ${check.detail}`);
      }
      const details = name => evidence.finalHealth.checks.find(check => check.name === name).detail;
      assert.match(details("history-batches"), /(?:^|; )pendingBatches=0(?:;|$)/);
      assert.match(details("history-batches"), /(?:^|; )pendingUpdates=0(?:;|$)/);
      assert.match(details("alarm-pipeline"), /(?:^|; )pending=0(?:;|$)/);
      const calculatedHistory = JSON.parse(details("calculation-history").split("; stats=")[1]);
      for (const field of ["ramPending", "ramBytes", "durablePending", "durableBytes"])
        assert.equal(calculatedHistory[field], "0", `final calculated history ${field}`);
      const transport = JSON.parse(details("raw-observation-transport"));
      assert.equal(transport.pendingFrames, 0); assert.equal(transport.pendingBytes, 0);
      conservation = await recordRawConservation();
      assert.equal(conservation.count, source.completed);
    }
    evidence.finalStatus = await status(); assert.deepEqual(evidence.finalStatus.commandFrames, []);
    evidence.mysqlStatementsAfterLoad = await mysqlStatementTimings();
    assert.equal(evidence.finalStatus.clients, 1); assert.equal(evidence.finalStatus.forwardRunning, true);
    for (const reader of readers) await captureReader(reader);
    saveReaderEvidence();
    for (const reader of readers) assert.deepEqual(reader.errors, []);
    evidence.complete = true; evidence.qualified = mode === "qualified";
    evidence.finishedAt = new Date().toISOString();
    evidence.measurementMilliseconds = Date.now() - measurementStart; save();
    console.log(`PASS: auxiliary mixed ${mode}, ${source.completed} source observations, raw ${conservation.count}, ${mode === "overflow" ? "explicit durable capacity gap" : "same capture exact durable conservation"}`);
  } catch (error) {
    evidence.failure = {message: error.message, phase: evidence.phase}; evidence.finishedAt = new Date().toISOString();
    for (const reader of readers) {
      try {await captureReader(reader, true);} catch (captureError) {reader.captureFailure = captureError.message;}
    }
    saveReaderEvidence();save();
    try {evidence.failureRuntime = await control("aux-runtime-status");} catch {}
    try {evidence.failureHealth = await health();} catch {}
    try {evidence.failureMysqlStatements = await mysqlStatementTimings();} catch {}
    try {evidence.failureMysqlCounters = await mysqlCounters();} catch {}
    try {if (rawStream) evidence.failureRaw = await rawHead();} catch {}
    save(); throw error;
  } finally {
    for (const reader of readers) await reader.context.close().catch(() => {});
  }
};

// Passed directly to Playwright. Keep all state and helpers inside the page.
function installRenderObservation({pointNames, wanted, projectId, revisionId, recovery}) {
  window.__auxRender?.observer?.disconnect();
  // Fixed 1 ms upper bounds. Keep the slow tail in the rank denominator
  // even when the requested percentile exceeds the histogram range.
  const latency = () => {
    const bins = new Uint32Array(10001);
    let count = 0, negative = 0, aboveRange = 0, overOneSecond = 0, maximumMilliseconds = null;
    let peakAtMilliseconds;
    const percentile = p => {
      if (!count) return null;
      let rank = Math.ceil(count * p / 100);
      for (let i = 0; i < bins.length; ++i) if ((rank -= bins[i]) <= 0) return i;
      return null;
    };
    return {
      add(milliseconds, at) {
        if (milliseconds < 0) {++negative; return;}
        ++count;
        if (milliseconds > 1000) ++overOneSecond;
        const bound = Math.ceil(milliseconds);
        if (maximumMilliseconds === null || bound > maximumMilliseconds) {
          maximumMilliseconds = bound;
          peakAtMilliseconds = at;
        }
        if (bound >= bins.length) ++aboveRange; else ++bins[bound];
      },
      summary: () => ({count, negative, aboveRange, overOneSecond, maximumMilliseconds, peakAtMilliseconds,
        p50Milliseconds: percentile(50), p95Milliseconds: percentile(95), p99Milliseconds: percentile(99)})
    };
  };
  const forwardToFrame = latency(), matchedForwardToFrame = latency(), frameToDom = latency();
  const tracks = new Map(Object.values(pointNames).map(id => [id, {latest: null, samples: 0, pending: []}]));
  const totals = {schemaVersion: 1, pointStateFrames: 0, framesWithoutNewSamples: 0,
    frameSamples: 0, repeatedFrameReads: 0, olderFrameReads: 0, unavailableFrameTimes: 0,
    matchedSamples: 0, unmatchedDomSamples: 0, supersededBeforeDom: 0, lateFrameSamples: 0,
    evictedFrameSamples: 0, slowFrames: [], omittedSlowFrames: 0, freshGaps: [], omittedFreshGaps: 0};
  const data = {startMilliseconds: Date.now(), samples: [], latest: {}, negative: 0,
    overflow: false, expectedRows: 32, duplicateOrOlder: 0, pageAlerts: [], deliveryErrors: 0};
  // IDs name candidate streams here. Only the offline summary can compare
  // the second ID with the business boundary that eventually became durable.
  const makeHandoff = () => {
    const socket = window.__auxTransport?.sockets.find(item => item.id === recovery.socketId);
    const state = {schemaVersion: 1, initialStreamId: recovery.pointStreamId,
      startedMilliseconds: data.startMilliseconds - recovery.started, untrustedFrames: 0,
      unexpectedStreamFrames: 0, changedBeforeWindow: Boolean(socket?.streamChanges)};
    if (socket?.streamChanges === 1) {
      state.changedStreamId = socket.lastCurrentStreamId;
      state.firstChangedMilliseconds = socket.firstChangedAt - recovery.started;
      state.lastInitialMilliseconds = socket.beforeChangeAt - recovery.started;
    } else if (socket?.streamChanges > 1) state.multipleChangesBeforeWindow = true;
    else if (socket?.lastCurrentAt) state.lastInitialMilliseconds = socket.lastCurrentAt - recovery.started;
    // Exactly three fixed histograms per stage, independent of socket count.
    const stages = {};
    const stageFor = (streamId, arrivedAt) => {
      if (!streamId) {++state.untrustedFrames; return;}
      const at = arrivedAt - recovery.started;
      let name = "initial";
      if (state.multipleChangesBeforeWindow || (state.changedStreamId && streamId !== state.changedStreamId)) {
        ++state.unexpectedStreamFrames;
        return;
      }
      if (streamId === state.initialStreamId) state.lastInitialMilliseconds = at;
      else {
        state.changedStreamId ??= streamId;
        state.firstChangedMilliseconds ??= at;
        name = at - state.firstChangedMilliseconds < 10000 ? "opening" : "later";
      }
      const stage = stages[name] ??= {frames: 0, freshFrames: 0, firstFrameMilliseconds: at,
        forwardToFrame: latency(), frameToDom: latency(), forwardToDom: latency()};
      ++stage.frames;
      stage.lastFrameMilliseconds = at;
      return stage;
    };
    const summary = () => {
      const result = {...state};
      for (const [name, stage] of Object.entries(stages))
        result[name] = {...stage, forwardToFrame: stage.forwardToFrame.summary(),
          frameToDom: stage.frameToDom.summary(), forwardToDom: stage.forwardToDom.summary()};
      return result;
    };
    return {stageFor, summary};
  };
  const handoff = recovery && makeHandoff();
  data.onFrame = (socket, points, arrivedAt, currentStream) => {
    if (socket.referencesKey !== wanted || socket.projectId !== projectId
        || socket.activeRevisionId !== revisionId || socket.clientClosedAt !== null) return;
    ++totals.pointStateFrames;
    const before = totals.frameSamples;
    const stage = handoff?.stageFor(currentStream, arrivedAt);
    let slowSamples = 0, maximumMilliseconds = 0;
    let gapSamples = 0, arrivalGapMs = 0, receivedGapMs = 0;
    for (const point of points) {
      const track = tracks.get(point.pointId);
      const {seconds, nanos} = point.state?.point?.receivedTime || {};
      if (!track || typeof seconds !== "string" || !/^-?[0-9]{1,19}$/.test(seconds)
          || !Number.isSafeInteger(Number(seconds) * 1000)
          || !Number.isInteger(nanos) || nanos < 0 || nanos >= 1000000000) {
        ++totals.unavailableFrameTimes; continue;
      }
      const received = Number(seconds) * 1000 + nanos / 1e6;
      if (received < data.startMilliseconds) continue;
      const instant = BigInt(seconds) * 1000000000n + BigInt(nanos);
      if (track.latest === instant) {++totals.repeatedFrameReads; continue;}
      if (track.latest !== null && instant < track.latest) {++totals.olderFrameReads; continue;}
      // At 1 Hz a newer sample can be fast but follow a long silence.
      // Compare successive fresh samples of the same subscribed point,
      // including across a validated stream switch. Never retain point IDs.
      if (track.latest !== null) {
        const arrival = arrivedAt - track.arrivedAt;
        const interval = Number(instant - track.latest) / 1e6;
        if (arrival >= 1500 || interval >= 1500) {
          ++gapSamples;
          arrivalGapMs = Math.max(arrivalGapMs, arrival);
          receivedGapMs = Math.max(receivedGapMs, Math.ceil(interval));
        }
      }
      track.arrivedAt = arrivedAt;
      track.latest = instant;
      ++track.samples;
      ++totals.frameSamples;
      const delay = arrivedAt - received;
      forwardToFrame.add(delay);
      if (stage) stage.forwardToFrame.add(delay, stage.lastFrameMilliseconds);
      if (delay >= 500) {
        ++slowSamples;
        maximumMilliseconds = Math.max(maximumMilliseconds, Math.ceil(delay));
      }
      // A simultaneous GET or an older subscription may already have
      // rendered this instant. Never assign the later message to that DOM.
      if (data.latest[point.pointId] >= instant) {++totals.lateFrameSamples; continue;}
      if (track.pending.length >= 32) {track.pending.shift(); ++totals.evictedFrameSamples;}
      track.pending.push({instant, arrivedAt, stage});
    }
    // Keep a bounded UTC timeline for comparing new samples with SCADA waits.
    // The histograms above continue counting every sample after the limit.
    if (slowSamples) {
      if (totals.slowFrames.length < 128)
        totals.slowFrames.push({arrivedAt, maximumMilliseconds, slowSamples});
      else ++totals.omittedSlowFrames;
    }
    if (gapSamples) {
      if (totals.freshGaps.length < 128)
        totals.freshGaps.push({arrivedAt, arrivalGapMs, receivedGapMs, gapSamples});
      else ++totals.omittedFreshGaps;
    }
    if (totals.frameSamples === before) ++totals.framesWithoutNewSamples;
    else if (stage) {
      const at = stage.lastFrameMilliseconds;
      ++stage.freshFrames;
      stage.firstFreshMilliseconds ??= at;
      if (stage.lastFreshMilliseconds !== undefined)
        stage.maximumFreshGapMilliseconds = Math.max(stage.maximumFreshGapMilliseconds ?? 0, at - stage.lastFreshMilliseconds);
      stage.lastFreshMilliseconds = at;
    }
  };
  const matchDom = (pointId, instant, received, renderedAt) => {
    const {pending} = tracks.get(pointId);
    while (pending.length && pending[0].instant < instant) {
      pending.shift(); ++totals.supersededBeforeDom;
    }
    if (pending[0]?.instant !== instant) {++totals.unmatchedDomSamples; return;}
    ++totals.matchedSamples;
    const {arrivedAt, stage} = pending.shift();
    matchedForwardToFrame.add(arrivedAt - received);
    frameToDom.add(renderedAt - arrivedAt);
    // A DOM mutation may follow the next stream's first frame. Retain the
    // exact originating stage with the per-point timestamp until matched.
    if (stage) {
      const at = renderedAt - recovery.started;
      stage.firstDomMilliseconds ??= at;
      stage.lastDomMilliseconds = at;
      stage.frameToDom.add(renderedAt - arrivedAt, at);
      stage.forwardToDom.add(renderedAt - received, at);
    }
  };
  data.deliverySummary = expectedPerPoint => {
    let pendingAtEnd = 0, expectedFrameSampleShortfall = 0;
    for (const track of tracks.values()) {
      pendingAtEnd += track.pending.length;
      // Relative to the 1 Hz workload, not a WebSocket packet loss count.
      if (expectedPerPoint !== null) expectedFrameSampleShortfall += Math.max(0, expectedPerPoint - track.samples);
    }
    return {...totals, pendingAtEnd, observerErrors: data.deliveryErrors,
      expectedFrameSampleShortfall: expectedPerPoint === null ? null : expectedFrameSampleShortfall,
      forwardToFrame: forwardToFrame.summary(), matchedForwardToFrame: matchedForwardToFrame.summary(),
      frameToDom: frameToDom.summary(), handoff: handoff?.summary()};
  };
  const inspect = () => {
    for (const alert of document.querySelectorAll("#data-browser-root .pc-data-error")) {
      const message = alert.textContent || "page_error";
      if (!data.pageAlerts.includes(message)) {
        if (data.pageAlerts.length >= 16) data.overflow = true;else data.pageAlerts.push(message.slice(0, 512));
      }
    }
    for (const row of document.querySelectorAll("#data-browser-root tbody tr")) {
      const name = row.querySelector(".pc-central-point-name")?.textContent;
      const pointId = pointNames[name];
      const cell = row.querySelector('td[title^="秒 "]');
      const timestamp = cell?.getAttribute("title") || "";
      const match = /^秒 (-?\d+) · 纳秒 (\d{9})$/.exec(timestamp);
      if (!pointId || !match) continue;
      const instant = BigInt(match[1]) * 1000000000n + BigInt(match[2]);
      // Empty/re-sync DOM must never erase this point's high-water mark.
      // Re-rendering an identical value/time does not create a new sample.
      if (data.latest[pointId] !== undefined && instant <= data.latest[pointId]) {
        ++data.duplicateOrOlder; continue;
      }
      data.latest[pointId] = instant;
      const received = Number(match[1]) * 1000 + Number(match[2]) / 1e6;
      if (received < data.startMilliseconds) continue;
      const renderedAt = Date.now(), lag = renderedAt - received;
      if (lag < 0) {++data.negative; continue;}
      if (data.samples.length >= 150000) {data.overflow = true; continue;}
      data.samples.push(lag);
      try {matchDom(pointId, instant, received, renderedAt);}
      catch {++data.deliveryErrors;}
    }
  };
  data.observer = new MutationObserver(inspect);
  data.observer.observe(document.querySelector("#data-browser-root"),
    {childList: true, attributes: true, characterData: true, subtree: true});
  window.__auxRender = data;
}
exports.installRenderObservation = installRenderObservation;
