import {createScadaRequester, ScadaApiError} from '../../src/common/scada-http.mjs';
import {validId, validUnsigned, validTime, validPoint, rangeFields, channelKeyFor} from './model.mjs';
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
  if (body?.schemaVersion !== 1 || body.projectId !== projectId || !Array.isArray(body.points) || body.points.length !== references.length) fail('实时点集返回范围不匹配。');
  const expected = new Map(references.map(ref => [JSON.stringify([ref.nodeId, ref.pointId]), ref]));
  const normalized = [];
  let oldRevision = false;
  for (const item of body.points) {
    const key = JSON.stringify([item?.nodeId, item?.pointId]);
    if (!expected.delete(key) || !['current', 'stale', 'unavailable'].includes(item.availability) || item.availability === 'unavailable' && item.state !== null || item.availability !== 'unavailable' && !item.state) fail('实时点集内容不匹配。');
    const state = item.state;
    if (!state) {normalized.push(item);continue;}
    const metadata = catalogPoints?.find(point => point.pointId === item.pointId);
    const source = metadata?.sources.find(source => source.nodeId === item.nodeId && source.enabled);
    if (state.schemaVersion !== 1 || state.projectId !== projectId || state.nodeId !== item.nodeId || !validId(state.configRevision) || !validId(state.instanceId) || !validId(state.streamId) || !validUnsigned(state.sessionEpoch) || !validUnsigned(state.nextSequence) || state.availability !== item.availability || !validPoint(state.point, item.pointId) || state.configRevision === activeRevisionId && source && (source.channelId !== state.point.channelId || source.bindingId !== state.point.bindingId)) fail('点位运行版本或来源已变化，请重新读取点表。');
    if (state.configRevision !== activeRevisionId) {
      oldRevision = true;
      normalized.push({...item, availability: 'stale', state: {...state, availability: 'stale'}});
    } else normalized.push(item);
  }
  return oldRevision ? {...body, points: normalized} : body;
}
export function createDataClient(context = {}, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);
  function catalogQuery(fields) {
    const query = new URLSearchParams({purpose: context.purpose || 'realtime', limit: String(fields.limit || 32)});
    for (const [key, value] of Object.entries(fields)) if (value !== '' && value !== undefined && value !== null) query.set(key, String(value));
    return queryString(query);
  }
  function checkCatalog(body, fields, list) {
    if (body?.schemaVersion !== 1 || body.purpose !== (context.purpose || 'realtime') || fields.projectId && body.projectId !== fields.projectId || !Array.isArray(body[list]) || body[list].length > (fields.limit || 32)) fail('运行目录返回范围不匹配。');
    if (fields.projectId && (!revision(body.activeRevisionId) || fields.expectedActiveRevisionId && body.activeRevisionId !== fields.expectedActiveRevisionId)) fail('运行目录版本已变化，请重新读取。');
  }
  const validSample = (sample, pointId) => sample && validId(sample.nodeId) && validId(sample.streamId) && validId(sample.configRevision) && validUnsigned(sample.sequence) && validPoint(sample.point, pointId);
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
      if (body.points.some(item => !validId(item.pointId) || !text(item.name, 200) || !text(item.unit, 32) || !text(item.valueKind, 32) || !revision(item.metadataRevisionId) || typeof item.metadataUnavailable !== 'boolean' || !['active', 'disabled', 'unbound', 'ambiguous', 'archived'].includes(item.sourceStatus) || typeof item.canReadRealtime !== 'boolean' || typeof item.canReadHistory !== 'boolean' || !Array.isArray(item.sources) || item.sources.length > 64 || item.sources.some(source => !validId(source.nodeId) || !validId(source.channelId) || !validId(source.bindingId) || typeof source.enabled !== 'boolean') || !Array.isArray(item.historySources) || item.historySources.length > 2 || new Set(item.historySources).size !== item.historySources.length || item.historySources.some(source => !['realtime', 'events'].includes(source))) || new Set(body.points.map(item => item.pointId)).size !== body.points.length || !cursor(body.nextAfterPointId, fields.afterPointId, body.points, 'pointId')) fail('点位目录或游标无效。');
      if (!ordered(body.points, 'pointId', fields.afterPointId) || context.purpose !== 'history' && fields.channelKey && body.points.some(point => !point.sources.some(source => channelKeyFor(source) === fields.channelKey))) fail('点位目录通道或分页范围无效。');
      return body;
    },
    async pointSet(references, activeRevisionId, points, signal) {
      const query = new URLSearchParams({projectId: context.projectId, points: JSON.stringify(references)});
      return validatePointSet(await request(`/api/v1/realtime/points/set?${queryString(query)}`, {signal}), context.projectId, references, activeRevisionId, points);
    },
    async history(pointId, source, range, after, signal, limit = 100) {
      if (!Number.isInteger(limit) || limit < 1 || limit > 100) throw new ScadaApiError(400, '历史单页预算须为1至100条。');
      const fields = {projectId: context.projectId, pointId, ...rangeFields(range), limit: String(limit)};
      if (after) for (const key of ['seconds', 'nanos', 'nodeId', 'instanceId', 'streamId', 'sessionEpoch', 'sequence']) if (key in after) fields[`after${key[0].toUpperCase()}${key.slice(1)}`] = String(after[key]);
      const body = await request(`/api/v1/history/${source === 'events' ? 'events' : 'points'}?${queryString(new URLSearchParams(fields))}`, {signal});
      checkRange(body, range);
      if (body.pointId !== pointId || !Array.isArray(body.samples) || body.samples.length > limit || typeof body.truncated !== 'boolean') fail('历史记录范围不匹配。');
      const samples = source === 'events' ? body.samples.map(sample => ({...sample, point: sample.event, sequence: sample.event?.sequence, configRevision: sample.event?.effectiveConfigRevision, inputSource: 'events'})) : body.samples.map(sample => ({...sample, inputSource: 'realtime'}));
      if (samples.some(sample => !validSample(sample, pointId) || source === 'events' && (sample.projectId !== context.projectId || sample.event.eventKind !== 'pointTransition' || !validId(sample.event.eventId)) || source !== 'events' && (!validId(sample.instanceId) || !validUnsigned(sample.sessionEpoch)))) fail('历史记录类型或来源无效。');
      const next = body.nextAfter ?? null;
      if (!body.truncated && next !== null || body.truncated && !samples.length || next && (!validTime(next) || !validId(next.nodeId) || !validId(next.streamId) || !validUnsigned(next.sequence) || source !== 'events' && (!validId(next.instanceId) || !validUnsigned(next.sessionEpoch)))) fail('历史分页游标无效。');
      if (samples.some(sample => instant(sample.point.receivedTime) < instant(range.from) || instant(sample.point.receivedTime) >= instant(range.through)) || next && (instant(next) < instant(range.from) || instant(next) >= instant(range.through) || after && JSON.stringify(next) === JSON.stringify(after))) fail('历史记录或游标超出时间范围。');
      return {...body, samples, nextAfter: next};
    },
    async trends(pointIds, range, signal) {
      const fields = {projectId: context.projectId, pointIds: pointIds.join(','), ...rangeFields(range), maxSamples: '100', sampling: 'raw'};
      const body = await request(`/api/v1/history/trends?${queryString(new URLSearchParams(fields))}`, {signal});
      checkRange(body, range);
      if (!Array.isArray(body.series) || body.series.length !== pointIds.length || body.series.reduce((total, series) => total + (series.samples?.length || 0), 0) > 100 || new Set(body.series.map(series => series.pointId)).size !== pointIds.length || body.series.some(series => !pointIds.includes(series.pointId) || typeof series.truncated !== 'boolean' || !Array.isArray(series.samples) || series.samples.some(sample => !validSample(sample, series.pointId)))) fail('多点历史返回范围或类型不匹配。');
      if (body.series.some(series => series.samples.some(sample => instant(sample.point.receivedTime) < instant(range.from) || instant(sample.point.receivedTime) >= instant(range.through)))) fail('多点历史样本超出时间范围。');
      return {...body, series: body.series.map(series => ({...series, samples: series.samples.map(sample => ({...sample, inputSource: 'realtime'}))}))};
    }
  };
}
