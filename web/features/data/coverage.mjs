import {validId, validUnsigned, validPoint} from './model.mjs';

const states = new Set(['current', 'missingFirstValue', 'sourceUnavailable', 'channelDisconnected', 'awaitingBaseline']);
export function validPointCoverage(coverage, availability, point) {
  if (!coverage || Object.keys(coverage).length !== 7 || coverage.schemaVersion !== 1
      || !/^[0-9a-f]{64}$/.test(coverage.catalogSha256) || !states.has(coverage.pointAvailability)
      || typeof coverage.streamTrusted !== 'boolean' || !validUnsigned(coverage.baselineSequence)
      || !validId(coverage.bindingId) || !validId(coverage.channelId)) return false;
  if (point && (point.bindingId !== coverage.bindingId || point.channelId !== coverage.channelId)) return false;
  if (coverage.pointAvailability === 'missingFirstValue' && point !== null) return false;
  return point === null ? availability === 'unavailable' && coverage.pointAvailability !== 'current'
    : availability === (coverage.streamTrusted && coverage.pointAvailability === 'current' ? 'current' : 'stale');
}
export function validCoverageReading(state, pointId) {
  return state?.schemaVersion === 2 && validId(state.projectId) && validId(state.nodeId)
    && validId(state.instanceId) && validId(state.configRevision) && validId(state.streamId)
    && validUnsigned(state.sessionEpoch) && validUnsigned(state.nextSequence)
    && (!state.coverage?.streamTrusted || state.sessionEpoch !== '0')
    && validUnsigned(state.coverage?.baselineSequence) && BigInt(state.coverage.baselineSequence) <= BigInt(state.nextSequence)
    && (state.point === null || validPoint(state.point, pointId))
    && validPointCoverage(state.coverage, state.availability, state.point);
}
