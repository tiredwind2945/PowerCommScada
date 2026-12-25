module.exports = address => {
  const url = new URL(address, 'http://localhost');
  const params = url.searchParams;
  const projectId = params.get('projectId') || 'collector-ui';
  const configRevision = 'pub', nodeId = 'node';
  const pointId = params.get('pointId') || 'power';
  const instant = seconds => ({seconds:String(seconds),nanos:0});
  const point = (value,time,quality={}) => ({pointId,bindingId:'bind1',channelId:'ch1',sourceGeneration:'1',
    value:{kind:'float64',value},receivedTime:instant(time),sourceTime:null,
    quality:{validity:'good',freshness:'fresh',test:false,substituted:false,raw:null,...quality}});
  if(url.pathname.endsWith('/history/aggregate')) {
    const start = Number(params.get('fromSeconds')), end = Number(params.get('throughSeconds'));
    const bucketSeconds = Number(params.get('bucketSeconds'));
    const buckets = [];
    let scanned = 0;
    for(let i=0; i<Math.ceil((end-start)/bucketSeconds); i++) {
      const time=start + i*bucketSeconds;
      const value = Math.round((47+5*Math.sin(i*.2)+5*Math.sin(i*.7)+1.7*Math.sin(i*3)+i*.46)*100)/100;
      const sample = {nodeId,configRevision,instanceId:'instance',streamId:'stream',sessionEpoch:'1',sequence:String(i+1),
        point:point(value,time,i===20?{validity:'bad'}:{})};
      const missing = i===35 || i===36;
      if(!missing)scanned++;
      const segments = missing?[]:[{count:'1',numeric:true,minimum:sample,maximum:sample,representatives:[sample]}];
      buckets.push({from:instant(time),through:instant(Math.min(time+bucketSeconds,end)),count:missing?'0':'1',missing,segments});
    }
    return {schemaVersion:1,projectId,pointId,from:instant(start),through:instant(end),complete:true,snapshotConsistency:'repeatableRead',
      timeBasis:'received',bucketSeconds,maximumGapSeconds:Number(params.get('gapSeconds')),scannedCount:String(scanned),buckets};
  }
  if(url.pathname.endsWith('/alarms/states')) {
    return {schemaVersion:1,projectId,configRevision,states:[['T1-Temp','critical','analogHigh'], ['101-Current','major','analogHigh'],
      ['103-Volt','warning','analogLow'], ['102-QF','information','qualityAbnormal']].map(([ruleId,severity,kind],i)=>({
        rule:{schemaVersion:3,projectId,configRevision,nodeId,ruleId,ruleVersion:'v1',pointId,bindingId:'bind1',channelId:'ch1',
          kind,severity,guidance:'',booleanValue:true,doublePointValue:'on',threshold:i===3?0:65,hysteresis:0,activationDelayMillis:0,recoveryDelayMillis:0},
        state:{rowVersion:'1',active:true,acknowledged:i===2,synchronized:i!==3,indeterminate:i===3,occurrenceId:'event-'+i,
          lastPoint:point(73,Math.floor(Date.now()/1000)-60*i)}
      }))};
  }
};
