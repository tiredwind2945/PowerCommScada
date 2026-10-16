import {createDirectory, createStation, createEquipment} from '../../features/equipment/model.mjs';
import {webcrypto} from 'node:crypto';
globalThis.crypto ||= webcrypto;
export function publishedFixture() {
  const directory = createDirectory('project-1'), station = createStation(), device = createEquipment(station.stationId);
  station.name = '站点';device.name = '门磁';device.category = 'security';
  device.slots = [{slotId: 'opened', name: '门开启', allowedPointTypes: ['single_point'], unit: '', required: true}];
  device.pointBindings = [{bindingId: 'device-binding', slotId: 'opened', pointId: 'point-1'}];
  directory.stations = [station];directory.equipment = [device];
  return {schemaVersion: '1', projectId: 'project-1', projectName: '试验工程', revisionId: 'published-1', revisionRowVersion: '9007199254740993', nodeActualStatus: 'not_verified', directory,
    channels: [{channelId: 'channel-1', nodeId: 'node-1', role: 'acquisition', protocolId: 'iec104', enabled: true, rowVersion: '1',
      iec104Client: {schemaVersion: 1, configType: 'iec104Client', remoteAddress: '192.0.2.10', port: 2404, localAddress: '', commonAddress: 1, stationTimeZone: 'UTC', autoReconnect: true, reconnectIntervalMs: 5000, automaticGeneralInterrogation: true}}],
    points: [{pointId: 'point-1', name: '门开启', type: 'single_point', unit: '', rowVersion: '1', historyPolicy: null,
      iec104Inputs: [{bindingId: 'binding-1', channelId: 'channel-1', ioa: 10, typeId: 1, enabled: true}]}]};
}
