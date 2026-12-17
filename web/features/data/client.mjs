import {validPointCoverage, validCoverageReading} from './coverage.mjs';
import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {validPointStateSemantics, validId, validUnsigned, validTime, validPoint, rangeFields, channelKeyFor, validCalculatedHistory, historyProjection, normalizeHistorySample} from './model.mjs';
const text = (value, maximum) => typeof value === 'string' && value.length <= maximum;
const revision = value => value === '' || value === null || validId(value);
const cursor = (value, after, items, key) => value === null || text(value, 200) && items.length > 0 && value === items.at(-1)[key] && value !== after;
const fail = message => {throw new ScadaApiError(502, message);};
// QUrlQuery uses URI decoding rather than form decoding: a literal '+' is
// preserved. Keep spaces as %20 while URLSearchParams already escapes '+' as %2B.
const queryString = query => query.toString().replace(/\+/g, '%20');
function ordered(items, key, after = '') {
  let previous = after;
  return items.every(item => {const current = item[key];if (current <= previous) return false;previous = current;return true;});
}
const instant = time => BigInt(time.seconds) * 1000000000n + BigInt(time.nanos);
export function validatePointSet(body, projectId, references, activeRevisionId, catalogPoints) {
  if (![1,2].includes(body?.schemaVersion) || body.projectId !== projectId || !Array.isArray(body.points) || body.points.length !== references.length) fail('实时点集返回范围不匹配。');
  const expected = new Map(references.map(ref => [JSON.stringify([ref.nodeId, ref.pointId]), ref]));
  const normalized = [];
  let oldRevision = false;
  for (const item of body.points) {
    const key = JSON.stringify([item?.nodeId, item?.pointId]);
    if (!expected.delete(key) || !['current', 'stale', 'unavailable'].includes(item.availability) || item.availability === 'unavailable' && item.state !== null || item.availability !== 'unavailable' && !item.state) fail('实时点集内容不匹配。');
    const state = item.state;
    const metadata = catalogPoints?.find(point => point.pointId === item.pointId);
    const source = metadata?.sources.find(source => source.nodeId === item.nodeId && source.enabled);
    if(item.coverage!==undefined){
      if(body.schemaVersion!==2||!validId(item.configRevision)||!validPointCoverage(item.coverage,item.availability,state?.point??null)
        ||state&&(state.schemaVersion!==2||Object.keys(item.coverage).some(key=>state.coverage?.[key]!==item.coverage[key])||state.configRevision!==item.configRevision)
        ||item.configRevision===activeRevisionId&&source&&(source.bindingId!==item.coverage.bindingId||source.channelId!==item.coverage.channelId))fail('逐点覆盖证据无效。');
    }
    if (!state) {normalized.push(item);continue;}
    if ((state.schemaVersion !== 1 && !(item.coverage&&validCoverageReading(state,item.pointId))) || state.projectId !== projectId || state.nodeId !== item.nodeId || !validId(state.configRevision) || !validId(state.instanceId) || !validId(state.streamId) || !validUnsigned(state.sessionEpoch) || !validUnsigned(state.nextSequence) || state.availability !== item.availability || !validPoint(state.point, item.pointId) || state.configRevision === activeRevisionId && source && (source.channelId !== state.point.channelId || source.bindingId !== state.point.bindingId)) fail('点位运行版本或来源已变化，请重新读取点表。');
    if (state.configRevision !== activeRevisionId) {
      oldRevision = true;
      normalized.push({...item, availability: 'stale', state: {...state, availability: 'stale'}});
    } else normalized.push(item);
  }
  return oldRevision ? {...body, points: normalized} : body;
}
export function createDataClient(context = {}, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher, {timeoutMs: 25000});
  function catalogQuery(fields) {
    const query = new URLSearchParams({purpose: context.purpose || 'realtime', limit: String(fields.limit || 32)});
    for (const [key, value] of Object.entries(fields)) if (value !== '' && value !== undefined && value !== null) query.set(key, String(value));
    return queryString(query);
  }
  function checkCatalog(body, fields, list) {
    if (body?.schemaVersion !== 1 || body.purpose !== (context.purpose || 'realtime') || fields.projectId && body.projectId !== fields.projectId || !Array.isArray(body[list]) || body[list].length > (fields.limit || 32)) fail('运行目录返回范围不匹配。');
    if (fields.projectId && (!revision(body.activeRevisionId) || fields.expectedActiveRevisionId && body.activeRevisionId !== fields.expectedActiveRevisionId)) fail('运行目录版本已变化，请重新读取。');
  }
  const validSample = (sample, pointId) => sample?.sourceKind === 'calculated' ? validCalculatedHistory(sample, pointId) && sample.projectId === context.projectId : sample && validId(sample.nodeId) && validId(sample.streamId) && validId(sample.configRevision) && validUnsigned(sample.sequence) && validPoint(sample.point, pointId);
  function checkRange(body, range) {
    if (body.schemaVersion !== 1 || body.projectId !== context.projectId || !validTime(body.from) || !validTime(body.through) || body.from.seconds !== range.from.seconds || body.from.nanos !== range.from.nanos || body.through.seconds !== range.through.seconds || body.through.nanos !== range.through.nanos) fail('历史返回范围或时间不匹配。');
  }
  return {
    async projects(fields = {}, signal) {
      const body = await request(`/api/v1/runtime/catalog/projects?${catalogQuery(fields)}`, {signal});
      checkCatalog(body, fields, 'projects');
      if (body.projects.some(item => !validId(item.projectId) || !text(item.name, 200) || typeof item.status !== 'string' || !revision(item.activeRevisionId)) || new Set(body.projects.map(item => item.projectId)).size !== body.projects.length || !cursor(body.nextAfterProjectId, fields.afterProjectId, body.projects, 'projectId')) fail('工程目录或游标无效。');
      if (!ordered(body.projects, 'projectId', fields.afterProjectId)) fail('工程目录分页顺序无效。');
      return body;
    },
    async channels(fields, signal) {
      const body = await request(`/api/v1/runtime/catalog/channels?${catalogQuery(fields)}`, {signal});
      checkCatalog(body, fields, 'channels');
      if (body.channels.some(item => !text(item.channelKey, 200) || !validId(item.nodeId) || !validId(item.channelId) || !text(item.name, 200) || typeof item.archived !== 'boolean') || new Set(body.channels.map(item => item.channelKey)).size !== body.channels.length || !cursor(body.nextAfterChannelKey, fields.afterChannelKey, body.channels, 'channelKey')) fail('通道目录或游标无效。');
      if (body.channels.some(channel => channel.channelKey !== channelKeyFor(channel)) || !ordered(body.channels, 'channelKey', fields.afterChannelKey)) fail('通道目录身份或分页顺序无效。');
      return body;
    },
    async points(fields, signal) {
      const body = await request(`/api/v1/runtime/catalog/points?${catalogQuery(fields)}`, {signal});
      checkCatalog(body, fields, 'points');
      if (fields.exactPointId && (body.points.length > 1 || body.points.some(point => point.pointId !== fields.exactPointId) || body.nextAfterPointId !== null)) fail('精确点位目录返回范围不匹配。');
        if (body.points.some(item => !validId(item.pointId) || !text(item.name, 200) || !text(item.unit, 32) || !text(item.valueKind, 32) || item.stateSemantics !== undefined && !validPointStateSemantics(item.stateSemantics,item.valueKind) || !revision(item.metadataRevisionId) || typeof item.metadataUnavailable !== 'boolean' || !['active', 'disabled', 'unbound', 'ambiguous', 'archived', 'calculated'].includes(item.sourceStatus) || item.historyRecording !== undefined && !['unknown','disabled','realtime','events','unsupported'].includes(item.historyRecording) || typeof item.canReadRealtime !== 'boolean' || typeof item.canReadHistory !== 'boolean' || !Array.isArray(item.sources) || item.sources.length > 64 || item.sources.some(source => !validId(source.nodeId) || !validId(source.channelId) || !validId(source.bindingId) || typeof source.enabled !== 'boolean') || !Array.isArray(item.historySources) || item.historySources.length > 2 || new Set(item.historySources).size !== item.historySources.length || item.historySources.some(source => !['realtime', 'events'].includes(source))) || new Set(body.points.map(item => item.pointId)).size !== body.points.length || !cursor(body.nextAfterPointId, fields.afterPointId, body.points, 'pointId')) fail('点位目录或游标无效。');
      if (fields.order === 'source' && body.indexFingerprint !== undefined && !/^[a-f0-9]{64}$/.test(body.indexFingerprint)) fail('点位目录授权版本无效。');
      if ((fields.order === 'source' ? body.points.some(point => point.pointId === fields.afterPointId) : !ordered(body.points, 'pointId', fields.afterPointId)) || context.purpose !== 'history' && fields.channelKey && body.points.some(point => !point.sources.some(source => channelKeyFor(source) === fields.channelKey))) fail('点位目录通道或分页范围无效。');
      return body;
    },
    async pointIndex(fields, signal) {
      const body = await request(`/api/v1/runtime/catalog/points?${catalogQuery({...fields,indexOnly:1})}`, {signal});
      checkCatalog(body, fields, 'points');
      if (fields.order !== 'source' || !fields.expectedActiveRevisionId || fields.limit !== 400 || !/^[a-f0-9]{64}$/.test(body.indexFingerprint || '') || body.points.some(item => !validId(item.pointId) || Object.keys(item).length !== 1 || item.pointId === fields.afterPointId) || new Set(body.points.map(item => item.pointId)).size !== body.points.length || !cursor(body.nextAfterPointId, fields.afterPointId, body.points, 'pointId')) fail('点位分页索引无效。');
      return body;
    },
    async pointSet(references, activeRevisionId, points, signal) {
      const query = new URLSearchParams({projectId: context.projectId, points: JSON.stringify(references)});
      return validatePointSet(await request(`/api/v1/realtime/points/set?${queryString(query)}`, {signal}), context.projectId, references, activeRevisionId, points);
    },
    async history(pointId, source, range, after, signal, limit = 100, newestFirst = false) {
      if (!Number.isInteger(limit) || limit < 1 || limit > 100) throw new ScadaApiError(400, '历史单页预算须为1至100条。');
      const fields = {projectId: context.projectId, ...rangeFields(range), limit: String(limit),
        ...(pointId ? {pointId} : {}), ...(newestFirst && source === 'events' ? {order:'desc'} : {})};
      if (after) for (const key of ['seconds', 'nanos', 'nodeId', 'instanceId', 'streamId', 'sessionEpoch', 'sourceKind', 'executionId', 'sequence']) if (key in after) fields[`after${key[0].toUpperCase()}${key.slice(1)}`] = String(after[key]);
      const body = await request(`/api/v1/history/${source === 'events' ? 'events' : 'points'}?${queryString(new URLSearchParams(fields))}`, {signal});
      checkRange(body, range);
      if (body.pointId !== pointId || !Array.isArray(body.samples) || body.samples.length > limit || typeof body.truncated !== 'boolean') fail('历史记录范围不匹配。');
      const samples = source === 'events' ? body.samples.map(sample => ({...sample, point: sample.event, sequence: sample.event?.sequence, configRevision: sample.event?.effectiveConfigRevision, inputSource: 'events'})) : body.samples.map(sample => {if (!validSample(sample, pointId) || sample.sourceKind !== 'calculated' && (!validId(sample.instanceId) || !validUnsigned(sample.sessionEpoch))) fail('历史记录类型或来源无效。');return normalizeHistorySample(sample);});
      if (source === 'events' && (body.retainedFrom != null && !validTime(body.retainedFrom) || samples.some(sample => !validId(sample.event?.pointId) || !validSample(sample, pointId || sample.event.pointId)
          || sample.pointName !== undefined && !text(sample.pointName,200)
          || sample.pointUnit !== undefined && !text(sample.pointUnit,32)
          || sample.pointStateSemantics !== undefined && (sample.pointStateSemantics?.origin !== 'manual'
            || !validPointStateSemantics(sample.pointStateSemantics,{singlePoint:'single_point',doublePoint:'double_point',enumeration:'enumeration'}[sample.event.value.kind]))
          || (sample.projectId !== context.projectId || sample.event.eventKind !== 'pointTransition' || !validId(sample.event.eventId) || sample.centerIngestedAt != null && !validTime(sample.centerIngestedAt)) ))) fail('历史记录类型或来源无效。');
      const next = body.nextAfter ?? null;
      if (!body.truncated && next !== null || body.truncated && !samples.length || next && (!validTime(next) || !validUnsigned(next.sequence) || (next.sourceKind === 'calculated' ? source === 'events' || !validId(next.executionId) : !validId(next.nodeId) || !validId(next.streamId) || source !== 'events' && (!validId(next.instanceId) || !validUnsigned(next.sessionEpoch))))) fail('历史分页游标无效。');
      if (samples.some(sample => instant(sample.point.receivedTime) < instant(range.from) || instant(sample.point.receivedTime) >= instant(range.through)) || next && (instant(next) < instant(range.from) || instant(next) >= instant(range.through) || after && JSON.stringify(next) === JSON.stringify(after))) fail('历史记录或游标超出时间范围。');
      return {...body, samples, nextAfter: next};
    },
    async retention(pointId, kind, operationId, signal) {
      const fields = {projectId: context.projectId, pointId, kind, ...(operationId ? {operationId} : {})};
      const body = await request(`/api/v1/history/retention?${queryString(new URLSearchParams(fields))}`, {signal});
      if (body?.schemaVersion !== 1 || body.projectId !== context.projectId || body.pointId !== pointId || body.kind !== kind || !body.result || typeof body.result !== 'object') fail('保留查询范围不匹配。');
      if (operationId && (body.result.recordId !== operationId || body.result.pointId !== pointId || body.result.kind !== kind || !['planned', 'completed', 'archived'].includes(body.result.payload?.state))) fail('清理操作回执不匹配。');
      if (!operationId && (typeof body.result.enabled !== 'boolean' || !validUnsigned(body.result.rowVersion) || !Number.isInteger(body.result.retentionDays) || body.result.retentionDays < 1 || body.result.retentionDays > 36500 || !Array.isArray(body.result.blockers) || body.result.blockers.some(code => !['persistentPin', 'unfinishedEventConsumer', 'unfinishedPackageOrRecovery', 'retentionDisabled'].includes(code)) || typeof body.result.cleanupEligible !== 'boolean')) fail('保留配置或保护状态无效。');
      if (!operationId && ((!validUnsigned(body.result.retainedRows) || !validUnsigned(body.result.retainedPayloadBytes)) || body.result.retainedFrom !== null && !validTime(body.result.retainedFrom) || body.result.cleanupEligible !== (body.result.blockers.length === 0) || typeof body.result.baselinePresent !== 'boolean' || body.result.baselinePresent && !/^[a-f0-9]{64}$/.test(body.result.baselineSha256 || '') || !Array.isArray(body.result.consumerWatermarks) || body.result.consumerWatermarks.length > 64 || body.result.consumerWatermarks.some(item => !validId(item.nodeId) || !validId(item.streamId) || !validUnsigned(item.sourceNext) || !validUnsigned(item.historyNext) || !validUnsigned(item.alarmNext)))) fail('保留水位或已保留数据盘点无效。');
      return body.result;
    },
    async retentionAction(pointId, kind, action, fields, signal) {
      if (!context.csrfToken || !['configure', 'prepare', 'execute'].includes(action)) throw new ScadaApiError(400, '保留维护会话或动作无效。');
      const body = await request('/api/v1/history/retention', {method: 'POST', signal, headers: {'Content-Type': 'application/json', 'X-CSRF-Token': context.csrfToken}, body: JSON.stringify({schemaVersion: 1, projectId: context.projectId, pointId, kind, action, ...fields})});
      if (body?.schemaVersion !== 1 || body.projectId !== context.projectId || body.pointId !== pointId || body.kind !== kind || !body.result || typeof body.result !== 'object' || fields.operationId && (body.result.recordId !== fields.operationId || body.result.pointId !== pointId || body.result.kind !== kind || !['planned', 'completed'].includes(body.result.payload?.state))) fail('保留操作结果未知，请查询原操作。');
      return body.result;
    },
    async snapshotExport(pointId, source, range, signal) {
      const kind = source === 'events' ? 'soe' : 'history';
      const fields = {projectId: context.projectId, pointId, ...rangeFields(range), limit: '500'};
      const body = await request(`/api/v1/history/${kind === 'soe' ? 'events' : 'points'}-export?${queryString(new URLSearchParams(fields))}`, {signal});
      checkRange(body, range);
      if (body.kind !== kind || body.pointId !== pointId || body.complete !== true || body.snapshotConsistency !== 'repeatableRead' || body.timeZone !== 'UTC' || !['received', 'receivedOrCalculated'].includes(body.timeBasis) || typeof body.generatedAt !== 'string' || !Number.isFinite(Date.parse(body.generatedAt)) || !text(body.producerVersion, 64) || !body.producerVersion || !Number.isInteger(body.pageCount) || body.pageCount < 1 || body.pageCount > 64 || !Array.isArray(body.samples) || body.samples.length > 32000 || body.sampleCount !== body.samples.length || new TextEncoder().encode(JSON.stringify(body)).length > 16 * 1024 * 1024) fail('导出快照不完整或超出预算。');
      const identities = new Set();
      for (const original of body.samples) {
        const sample = kind === 'soe' ? {...original, point: original.event, sequence: original.event?.sequence, configRevision: original.event?.effectiveConfigRevision} : original;
        if (!validSample(sample, pointId) || kind === 'soe' && (original.projectId !== context.projectId || original.event?.eventKind !== 'pointTransition' || !validId(original.event?.eventId)) || kind === 'history' && sample.sourceKind !== 'calculated' && (!validId(sample.instanceId) || !validUnsigned(sample.sessionEpoch)) || instant(historyProjection(sample).receivedTime) < instant(range.from) || instant(historyProjection(sample).receivedTime) >= instant(range.through)) fail('导出样本的类型、来源或时间无效。');
        const identity = sample.sourceKind === 'calculated' ? JSON.stringify(['calculated', sample.pointId, sample.executionId, sample.sequence]) : JSON.stringify([sample.nodeId, sample.instanceId, sample.streamId, sample.sessionEpoch, sample.sequence]);
        if (identities.has(identity)) fail('导出快照含重复样本。'); identities.add(identity);
      }
      return body;
    },
    async aggregate(pointId, range, bucketSeconds, gapSeconds, signal) {
      if (!Number.isInteger(bucketSeconds) || bucketSeconds < 1 || bucketSeconds > 31 * 86400 || !Number.isInteger(gapSeconds) || gapSeconds < 1 || gapSeconds > 3650 * 86400) throw new ScadaApiError(400, '聚合分桶或缺测间隔无效。');
      const fields = {projectId: context.projectId, pointId, ...rangeFields(range), limit: '500', bucketSeconds: String(bucketSeconds), gapSeconds: String(gapSeconds)};
      const body = await request(`/api/v1/history/aggregate?${queryString(new URLSearchParams(fields))}`, {signal});
      checkRange(body, range);
      if (body.pointId !== pointId || body.complete !== true || body.snapshotConsistency !== 'repeatableRead' || !['received', 'receivedOrCalculated'].includes(body.timeBasis) || body.bucketSeconds !== bucketSeconds || body.maximumGapSeconds !== gapSeconds || !validUnsigned(body.scannedCount) || !Array.isArray(body.buckets) || !body.buckets.length || body.buckets.length > 512) fail('聚合结果范围或完整性无效。');
      let previous = instant(range.from), count = 0n, segments = 0;
      const samples = [];
      for (const bucket of body.buckets) {
        if (!validTime(bucket.from) || !validTime(bucket.through) || instant(bucket.from) !== previous || instant(bucket.through) <= previous || instant(bucket.through) > instant(range.through) || !validUnsigned(bucket.count) || bucket.missing !== (bucket.count === '0') || !Array.isArray(bucket.segments)) fail('聚合桶边界或缺测标记无效。');
        previous = instant(bucket.through); let bucketCount = 0n;
        for (const segment of bucket.segments) {
          if (!validUnsigned(segment.count) || segment.count === '0' || typeof segment.numeric !== 'boolean' || !Array.isArray(segment.representatives) || !segment.representatives.length || segment.representatives.length > 4) fail('聚合断点证据无效。');
          const witness = sample => validSample(sample, pointId) && (sample.sourceKind === 'calculated' || validId(sample.instanceId) && validUnsigned(sample.sessionEpoch)) && instant(historyProjection(sample).receivedTime) >= instant(bucket.from) && instant(historyProjection(sample).receivedTime) < instant(bucket.through) && segment.representatives.some(item => JSON.stringify(item) === JSON.stringify(sample));
          if (segment.numeric ? !witness(segment.minimum) || !witness(segment.maximum) : segment.minimum !== null || segment.maximum !== null) fail('聚合极值的类型或来源无效。');
          segments++; bucketCount += BigInt(segment.count);
          for (const sample of segment.representatives) {
            if (!validSample(sample, pointId) || sample.sourceKind !== 'calculated' && (!validId(sample.instanceId) || !validUnsigned(sample.sessionEpoch)) || instant(historyProjection(sample).receivedTime) < instant(bucket.from) || instant(historyProjection(sample).receivedTime) >= instant(bucket.through)) fail('聚合代表样本无效。');
            samples.push(normalizeHistorySample(sample));
          }
        }
        if (bucketCount !== BigInt(bucket.count)) fail('聚合桶计数与分段不一致。');
        count += bucketCount;
      }
      if (previous !== instant(range.through) || count !== BigInt(body.scannedCount) || segments > 1024) fail('聚合扫描或断点计数不完整。');
      return {...body, samples, nextAfter: null, truncated: false, aggregationBuckets: body.buckets};
    },
    async trends(pointIds, range, signal) {
      const fields = {projectId: context.projectId, pointIds: pointIds.join(','), ...rangeFields(range), maxSamples: '100', sampling: 'raw'};
      const body = await request(`/api/v1/history/trends?${queryString(new URLSearchParams(fields))}`, {signal});
      checkRange(body, range);
      if (!Array.isArray(body.series) || body.series.length !== pointIds.length || body.series.reduce((total, series) => total + (series.samples?.length || 0), 0) > 100 || new Set(body.series.map(series => series.pointId)).size !== pointIds.length || body.series.some(series => !pointIds.includes(series.pointId) || typeof series.truncated !== 'boolean' || !Array.isArray(series.samples) || series.samples.some(sample => !validSample(sample, series.pointId)))) fail('多点历史返回范围或类型不匹配。');
      if (body.series.some(series => series.samples.some(sample => instant(historyProjection(sample).receivedTime) < instant(range.from) || instant(historyProjection(sample).receivedTime) >= instant(range.through)))) fail('多点历史样本超出时间范围。');
      return {...body, series: body.series.map(series => ({...series, samples: series.samples.map(normalizeHistorySample)}))};
    }
  };
}
