import {createScadaRequester, ScadaApiError} from '../../shared/http/scada-http.mjs';
import {channelView} from '../channels/scada-client.mjs';
import {pointView} from '../points/scada-client.mjs';
import {validateClient} from '@powercomm/channel-ui/model';
import {validatePoint} from '@powercomm/point-ui/model';
import {validId, validVersion, validateDirectory} from '../equipment/model.mjs';
const types = ['single_point', 'double_point', 'analog', 'counter', 'enumeration', 'text'];
const fail = () => {throw new ScadaApiError(502, '已发布配置的范围、版本或引用无法核验，请重新读取。');};
const ordered = (rows, key) => rows.every((row, i) => validId(row?.[key]) && (!i || rows[i - 1][key] < row[key]));
export function validatePublishedConfiguration(body, projectId, revisionId) {
  const keys = ['schemaVersion', 'projectId', 'projectName', 'revisionId', 'revisionRowVersion', 'nodeActualStatus', 'channels', 'points', 'directory'];
  if (!body || Object.keys(body).length !== keys.length || !keys.every(key => Object.hasOwn(body, key)) ||
      body.schemaVersion !== '1' || body.projectId !== projectId || body.revisionId !== revisionId ||
      !validId(projectId) || !validId(revisionId) || !validVersion(body.revisionRowVersion) || body.revisionRowVersion === '0' ||
      typeof body.projectName !== 'string' || body.projectName.length > 200 || body.nodeActualStatus !== 'not_verified' ||
      !Array.isArray(body.channels) || body.channels.length > 256 || !Array.isArray(body.points) || body.points.length > 2000 ||
      !ordered(body.channels, 'channelId') || !ordered(body.points, 'pointId')) fail();
  for (const channel of body.channels) {
    if (!validId(channel.nodeId) || !validVersion(channel.rowVersion) || channel.rowVersion === '0' ||
        !['acquisition', 'forward', 'bidirectional'].includes(channel.role) || typeof channel.enabled !== 'boolean' ||
        typeof channel.protocolId !== 'string' || !channel.protocolId ||
        channel.protocolId === 'iec104' && (!channel.iec104Client || validateClient(channel.iec104Client)) ||
        channel.protocolId !== 'iec104' && channel.iec104Client !== null) fail();
  }
  const channelIds = new Set(body.channels.map(channel => channel.channelId));
  for (const point of body.points) {
    if (!validVersion(point.rowVersion) || point.rowVersion === '0' || !Array.isArray(point.iec104Inputs) || point.iec104Inputs.length > 16 ||
        validatePoint(pointView(point), {allowEmptyInputs: true, typeOptions: types.map(value => ({value}))}) ||
        point.iec104Inputs.some(input => !channelIds.has(input.channelId))) fail();
  }
  if (body.directory !== null && (body.directory?.projectId !== projectId || validateDirectory(body.directory).length ||
      body.directory.equipment.some(device => device.pointBindings.some(binding => !body.points.some(point => point.pointId === binding.pointId))))) fail();
  return {...body, channels: body.channels.map(channelView), points: body.points.map(pointView)};
}
export function createPublishedConfigurationClient({projectId, revisionId}, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);
  return {async read(signal) {
    if (!validId(projectId) || !validId(revisionId)) fail();
    const body = await request('/api/v1/engineering/published?' + new URLSearchParams({projectId, revisionId}), {signal});
    return validatePublishedConfiguration(body, projectId, revisionId);
  }};
}

export function validatePublishedPage(body, projectId, revisionId, options = {}) {
  const {pointCount, nextAfterPointId, filter, directory, ...base} = body || {};
  const {afterPointId = '', channelId = '', equipmentId = '', text = '', limit = 50, expectedRevisionRowVersion = ''} = options;
  if (!Number.isSafeInteger(limit) || limit < 1 || limit > 100 ||
      !Number.isSafeInteger(pointCount) || pointCount < 0 || pointCount > 100000 ||
      !filter || Object.keys(filter).length !== 3 || filter.channelId !== channelId || filter.equipmentId !== equipmentId || filter.text !== text ||
      !Array.isArray(base.points) || base.points.length > limit || base.points.length > pointCount ||
      (!afterPointId && !channelId && !equipmentId && !text && base.points.length !== Math.min(limit, pointCount)) ||
      (expectedRevisionRowVersion && base.revisionRowVersion !== expectedRevisionRowVersion) ||
      (nextAfterPointId !== null && (!validId(nextAfterPointId) || base.points.length !== limit || nextAfterPointId !== base.points.at(-1)?.pointId))) fail();
  // Only the requested page is present. Directory references to other pages
  // remain valid; never fetch all points just to validate the visible subset.
  const result = validatePublishedConfiguration({...base, directory: null}, projectId, revisionId);
  if (directory !== null && (directory?.projectId !== projectId || validateDirectory(directory).length)) fail();
  if (channelId && !result.channels.some(channel => channel.id === channelId)) fail();
  const device = equipmentId ? directory?.equipment.find(item => item.equipmentId === equipmentId) : null;
  if (equipmentId && !device) fail();
  for (const point of result.points) {
    if (point.id <= afterPointId || channelId && !point.inputs.some(input => input.channelId === channelId) ||
        device && !device.pointBindings.some(binding => binding.pointId === point.id)) fail();
  }
  return {...result, directory, pointCount, nextAfterPointId, filter};
}

export function createPublishedPageClient({projectId, revisionId}, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);
  return {async read(options = {}, signal) {
    const {afterPointId = '', channelId = '', equipmentId = '', text = '', limit = 50, expectedRevisionRowVersion = ''} = options;
    if (!validId(projectId) || !validId(revisionId) || !Number.isInteger(limit) || limit < 1 || limit > 100 ||
        [afterPointId, channelId, equipmentId].some(id => id && !validId(id)) ||
        typeof text !== 'string' || text.length > 128 || /[\u0000-\u001f]/u.test(text) ||
        expectedRevisionRowVersion && (!validVersion(expectedRevisionRowVersion) || expectedRevisionRowVersion === '0') ||
        afterPointId && !expectedRevisionRowVersion) fail();
    const query = new URLSearchParams({projectId, revisionId, limit: String(limit)});
    for (const [key, value] of Object.entries({afterPointId, channelId, equipmentId, text, expectedRevisionRowVersion})) if (value) query.set(key, value);
    const body = await request('/api/v1/engineering/published/page?' + query, {signal});
    return validatePublishedPage(body, projectId, revisionId, options);
  }};
}
