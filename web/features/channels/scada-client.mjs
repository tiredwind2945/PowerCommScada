import {ScadaApiError as ChannelApiError, createScadaRequester} from '../../shared/http/scada-http.mjs';
export {ChannelApiError};
const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const versionPattern = /^[1-9][0-9]*$/;
const validVersion = value => typeof value === 'string' && versionPattern.test(value);
const validId = value => typeof value === 'string' && idPattern.test(value);
export function channelView(channel) {
  return {id: channel.channelId, nodeId: channel.nodeId, protocol: channel.protocolId,
    roleLabel: {acquisition: '采集', forward: '转发', bidirectional: '双向'}[channel.role],
    enabled: channel.enabled, rowVersion: channel.rowVersion, settings: channel.iec104Client,
    statusLabel: '草稿 · 运行状态另行核验'};
}
export function createScadaChannelClient({projectId, csrfToken}, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher);

  function channelValid(channel) {
    return validId(channel.channelId) && validId(channel.nodeId) &&
      validVersion(channel.rowVersion) && typeof channel.enabled === 'boolean' &&
      ['acquisition', 'forward', 'bidirectional'].includes(channel.role) && typeof channel.protocolId === 'string';
  }
  return {
    async list(revisionId, afterChannelId = '', signal) {
      const query = new URLSearchParams({projectId, revisionId, limit: '50'});
      if (afterChannelId) query.set('afterChannelId', afterChannelId);
      const body = await request(`/api/v1/draft-channels/list?${query}`, {signal});
      if (body.schemaVersion !== '1' || body.projectId !== projectId || body.revisionId !== revisionId ||
          !validVersion(body.revisionRowVersion) || !Array.isArray(body.channels) || body.channels.length > 50 ||
          !body.channels.every(channelValid) || (body.nextAfterChannelId !== null && !validId(body.nextAfterChannelId)))
        throw new ChannelApiError(502, '通道列表与当前工程不匹配，请重新读取。');
      let previous = afterChannelId;
      for (const channel of body.channels) {if (channel.channelId <= previous) throw new ChannelApiError(502, '通道分页顺序异常。'); previous = channel.channelId;}
      if (body.nextAfterChannelId !== null && (!body.channels.length || body.nextAfterChannelId !== previous)) throw new ChannelApiError(502, '通道分页游标异常。');
      return {...body, channels: body.channels.map(channelView)};
    },
    async remove(revisionId, revisionRowVersion, channel, signal) {
      const result = await request('/api/v1/draft-channels', {method: 'DELETE', signal,
        headers: {'Content-Type': 'application/json', 'X-CSRF-Token': csrfToken},
        body: JSON.stringify({schemaVersion: '1', projectId, revisionId, channelId: channel.id,
          expectedRevisionRowVersion: revisionRowVersion, expectedChannelRowVersion: channel.rowVersion})});
      if (result.schemaVersion !== '1' || result.projectId !== projectId || result.revisionId !== revisionId ||
          result.channelId !== channel.id || result.deleted !== true || !validVersion(result.revisionRowVersion) ||
          BigInt(result.revisionRowVersion) !== BigInt(revisionRowVersion) + 1n)
        throw new ChannelApiError(502, '删除结果不匹配，请重新读取草稿核验。');
      return result;
    },
    async save(revisionId, revisionRowVersion, channel, editing, signal) {
      const body = {schemaVersion: '1', projectId, revisionId, channelId: channel.id, nodeId: channel.nodeId,
        expectedRevisionRowVersion: revisionRowVersion, enabled: channel.enabled,
        iec104Client: channel.protocol === 'iec61850' ? null : {...channel.settings, schemaVersion: 1, configType: 'iec104Client'}};
      if (channel.protocol === 'iec61850') body.protocolId = 'iec61850';
      if (editing) body.expectedChannelRowVersion = channel.rowVersion;
      const result = await request('/api/v1/draft-channels', {method: editing ? 'PUT' : 'POST', signal,
        headers: {'Content-Type': 'application/json', 'X-CSRF-Token': csrfToken}, body: JSON.stringify(body)});
      if (result.schemaVersion !== '1' || result.projectId !== projectId || result.revisionId !== revisionId ||
          result.channelId !== channel.id || result.nodeId !== channel.nodeId || !channelValid(result))
        throw new ChannelApiError(502, '保存结果不匹配，请重新读取通道核验。');
      return channelView(result);
    }
  };
}
