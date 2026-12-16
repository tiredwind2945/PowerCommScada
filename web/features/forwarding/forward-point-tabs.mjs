export const forwardCounterTab=['other','遥脉'];
export const forwardMaintenanceKind=(type,kind)=>type==='counter'?'other':kind==='signal'?'signal':kind==='measurement'?'measurement':null;
export const supportsCounterForwarding=destination=>destination.protocol!=='iec104Server'
  &&!(destination.protocol==='udpSender'&&destination.udpSender?.payloadProfileId==='ev8000.point.v1');
