'use strict';
const assert=require('node:assert/strict');
const fs=require('node:fs'),path=require('node:path');
const delay=ms=>new Promise(r=>setTimeout(r,ms));
module.exports=async function({seconds,control,until,recover,readiness,stopReceiver,startReceiver,receiverStatus,evidence,save}) {
 const base=await until(async()=>{const s=await control('partition-joint-inventory');evidence.jointBaselineCheck=s;save();return s.ok&&s.eventHistoryLag===0?s:false;},'joint baseline consumers',60000);
 assert.equal(base.alarmStates,80);assert.equal(base.events,base.uniqueEvents);
 evidence.joint={seconds,load:'80 CP56 single points at 1Hz; 100000 inputs / 80 sources / one IEC104 destination',baseline:base,samples:[],faults:[],complete:false};save();
 if(!seconds)return;
 const start=Date.now(),short=seconds===120;
 const fault=async(name,fn)=>{const entry={name,startedMs:Date.now()-start};evidence.joint.faults.push(entry);save();await fn();entry.completedMs=Date.now()-start;entry.source=await control('partition-joint-status');entry.watermark=await control('event-watermark');save();};
 await control('partition-joint-start');
 let center=false,receiver=false,forward=false,source=false,sql=false,trust=false;
 while(Date.now()-start<seconds*1000 || !(center&&receiver&&forward&&source&&sql&&trust)){
   const elapsed=Date.now()-start;
   if(!center&&elapsed>seconds*1000*.15){center=true;await fault('center offline while source and output continue',async()=>{
     await control('scada-stop');await delay(short?3000:30000);
     const during=await control('partition-joint-status');assert.equal(during.errors,0);
     assert.equal(receiverStatus()?.connected,true);evidence.joint.centerOffline= during;
     await control('scada-start');await recover('center');
   });}
   if(!receiver&&elapsed>seconds*1000*.35){receiver=true;await fault('destination reconnect with full GI',async()=>{
     await stopReceiver();await delay(short?3000:30000);await startReceiver();
     await until(()=>{const s=receiverStatus();return s?.capacityProfile?.unique===100000&&s.capacityProfile.lastGiUnique===100000;},'destination full GI',180000);
   });}
   if(!source&&elapsed>seconds*1000*.55){source=true;await fault('source 0 offline; other 79 sources continue',async()=>{
     await control('partition-joint-source-pause');await until(async()=>{const s=await control('partition-joint-status');return s.sourcePending===0;},'source 0 final receipts before disconnect');
     await control('partition-joint-source-stop');await delay(short?3000:30000);await control('partition-joint-source-start');
     await delay(short?6000:15000);await control('partition-joint-source-resume');
     const ready=await until(async()=>{const b=await readiness();return b?.runtimeReady?b:false;},'source resynchronization restores all partitions without republishing',60000);
     assert.deepEqual(ready.nodes.map(n=>n.taskRowVersion),evidence.restartedBatch.nodes.map(n=>n.taskRowVersion));
     evidence.joint.sourceRecovered={runtimeReady:ready.runtimeReady,batchId:ready.batchId,taskVersions:ready.nodes.map(n=>n.taskRowVersion)};save();
   });}
   if(!sql&&elapsed>seconds*1000*.65){sql=true;await fault('history SQL insert rejected while SOE and output continue',async()=>{
     const failures=()=>fs.readFileSync(evidence.fixtureLogs.scada,'utf8').split('PARTITION_HISTORY_REJECTED').length-1;
     const failedBefore=failures(),began=Date.now();
     evidence.joint.historyFault={failedBefore};
     await control('history-write-block');try{
       // CREATE TRIGGER drains transactions already using this table. Capture
       // the baseline afterward so an earlier commit cannot race the count.
       const before=await control('partition-history-inventory');assert.equal(before.ok,true);
       evidence.joint.historyFault.before=before;
       // Exercise real-time history too: the regular 1Hz points use event
       // policies, so those observations alone cannot hit history_samples.
       const sent=await control('partition-history-update',{first:99920,count:80,step:2});
       assert.equal(sent.completed,80);evidence.joint.historyFault.sourceSubmission=sent;
       await until(()=>failures()>failedBefore,'actual real-time history SQL rejection',10000);
       // Match the long-run SQL outage in the short prerequisite too.
       await delay(Math.max(0,10000-(Date.now()-began)));
       const blocked=await control('partition-history-inventory');assert.equal(blocked.rows,before.rows);
       evidence.joint.historyFault.blocked=blocked;evidence.joint.historyFault.failedDuring=failures();save();
     }finally{await control('history-write-unblock');}
     evidence.joint.historyFault.recovered=await until(async()=>{
       const s=await control('partition-history-inventory');return s.ok&&s.rows===evidence.joint.historyFault.before.rows+80?s:false;
     },'all 80 retained real-time history samples after SQL recovery',60000);save();
   });}
   if(!forward&&elapsed>seconds*1000*.75){forward=true;await fault('Forward process restart at quiescent input boundary',async()=>{
     await control('partition-joint-pause');
     const paused=await until(async()=>{const s=await control('partition-joint-status');return s.pending===0?s:false;},'source receipts settled before Forward restart');
     evidence.joint.pausedSource=paused;save();
     await until(async()=>{const s=await control('partition-joint-inventory');evidence.joint.preRestartInventory=s;save();return s.ok&&s.events===base.events+paused.completed&&s.eventHistoryLag===0;},'accepted SOE durable before Forward restart',180000);
     await until(async()=>{const s=await control('event-status');return s.queued===0;},'durable event queue drained before restart',60000);
     await control('forward-stop');await control('forward-start');await recover('forward');await control('partition-joint-start');
   });}
   if(!trust&&elapsed>seconds*1000*.9){trust=true;await fault('node trust revoked and restored with original credential',async()=>{
     assert.equal((await control('partition-joint-trust-disable')).updated,true);
     await delay(5000);const before=await control('event-watermark');await delay(10000);const after=await control('event-watermark');
     assert.equal(after.persistedWatermark,before.persistedWatermark);assert.ok(after.queued>before.queued);assert.equal(receiverStatus()?.connected,true);
     assert.equal((await control('partition-joint-trust-enable')).updated,true);await recover('trust');
   });}
   const status=await control('partition-joint-status'),eventStatus=await control('event-watermark');
   evidence.joint.samples.push({elapsedMs:Date.now()-start,...status,events:{persistedWatermark:eventStatus.persistedWatermark,queued:eventStatus.queued}});save();
   assert.equal(status.errors,0);assert.ok(status.pending<=320);
   console.log('JOINT',Math.round((Date.now()-start)/1000),'/'+seconds,'seconds; source observations',status.completed);
   await delay(short?1000:30000);
 }
 await control('partition-joint-pause');
 const sourceEnd=await until(async()=>{const s=await control('partition-joint-status');return s.pending===0?s:false;},'source final receipts');
 assert.equal(sourceEnd.offered,sourceEnd.accepted);assert.equal(sourceEnd.accepted,sourceEnd.completed);assert.equal(sourceEnd.errors,0);
 const final=await until(async()=>{const s=await control('partition-joint-inventory');return s.ok&&s.events===base.events+sourceEnd.completed&&s.eventHistoryLag===0?s:false;},'all accepted SOE durable and consumed',180000);
 assert.equal(final.events,final.uniqueEvents);assert.equal(final.alarmStates,80);
 const verified=await control('partition-joint-inventory',{verify:true});
 evidence.joint.finalSource=sourceEnd;evidence.joint.finalInventory=final;evidence.joint.verified=verified;save();
 assert.equal(verified.ok,true);
 assert.equal(verified.eventInvalid,0);assert.equal(verified.eventVerified,final.events);assert.equal(verified.jointEvents,sourceEnd.completed);assert.equal(verified.sourceDigest,sourceEnd.sourceDigest);
 assert.equal(verified.historyEventInvalid,0);assert.equal(verified.historyEventVerified,verified.expectedEventHistory);assert.equal(verified.historyEventIdentitiesMatch,true);
 assert.equal(verified.transitionsInvalid,0);assert.equal(verified.transitionsVerified,final.alarmTransitions);evidence.joint.verified=verified;
 const queue=await until(async()=>{const s=await control('event-status');return s.queued===0?s:false;},'Forward durable event ACK cleanup',60000);
 const output=await until(()=>{const s=receiverStatus();return s?.connected&&s.capacityProfile.unique===100000&&s.capacityProfile.invalidLatest===0?s:false;},'final 100000 output values',180000);
 // All sources have resumed before the trust fault and final pause. Compare
 // their last complete 1Hz cycle with independently received wire values.
 const outputValues=await until(()=>{
   const latest=new Map(),directory=path.resolve(process.env.POWERCOMMSCADA_PARTITION_HISTORY_EVIDENCE||'.build/partition-history-20261103/e2e','receiver');
   for(const name of ['samples.previous.jsonl','samples.jsonl']) {
     let raw;try{raw=fs.readFileSync(path.join(directory,name),'utf8');}catch{continue;}
     for(const line of raw.split('\n')){let p;try{p=JSON.parse(line);}catch{continue;}
       if(p.ioa>=1&&p.ioa<=100000&&(p.ioa-1)%1250===0)latest.set((p.ioa-1)/1250,p);}
   }
   if(latest.size!==80)return false;
   for(let c=0;c<80;++c){const p=latest.get(c);if(p.typeId!==1||p.quality!==0||p.sourceTime.kind!==0||p.value!==((sourceEnd.cycles-1+c)%2===0))return false;}
   return [...latest].sort((a,b)=>a[0]-b[0]);
 },'all 80 final source values at independent output',30000);
 evidence.joint.finalOutputValues=outputValues;
 assert.ok(center&&receiver&&forward&&source&&sql&&trust,'every fault must execute');
 evidence.joint.final={source:sourceEnd,database:final,queue,output,elapsedMs:Date.now()-start};
 // Live history and alarms are checked separately from durable SOE: source/Forward
 // reconnect establishes a new baseline, never replays an unproven live interval.
 assert.ok(final.history>=base.history);assert.ok(final.eventHistoryRows>base.eventHistoryRows);assert.ok(final.alarmTransitions>base.alarmTransitions);
 evidence.joint.complete=true;save();
};
