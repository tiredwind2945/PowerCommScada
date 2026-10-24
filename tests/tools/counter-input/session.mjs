import fs from 'node:fs';
import path from 'node:path';
import {catalog} from './catalog.mjs';
import {openTrial as open,until,writeEvidence} from '../specialized-monitoring/session.mjs';
export {until,writeEvidence};
export function validateTrial(manifest,config){
  const flags=['enabled','protocolEnabled','automaticProtocolEnabled','protocolReleaseEnabled'];
  const origin=new URL(manifest.origin);
  if(manifest.schemaVersion!==1||manifest.scenarioProfile!=='counter-input'||manifest.purpose!=='simulation'||manifest.readOnly!==true||manifest.nodeId!=='counter-input-node'||manifest.projectId!=='default-project'||origin.protocol!=='http:'||origin.hostname!=='127.0.0.1'||origin.username||origin.password||origin.pathname!=='/'||origin.search||origin.hash||config.http?.listenAddress!=='127.0.0.1'||String(config.http?.port)!==origin.port||flags.some(flag=>config.control?.[flag]!==false)||Object.keys(config.control).some(key=>!flags.includes(key)))throw Error('Expected private read-only cumulative input trial');
  if(manifest.channels.length!==1||manifest.channels[0].channelId!=='counter-monitoring'||manifest.points.length!==2||manifest.points.some(p=>p.type!=='counter'||![15,37].includes(p.typeId)||p.channelId!=='counter-monitoring'))throw Error('Unexpected counter fixture input');
  if(JSON.stringify(manifest.points)!==JSON.stringify(catalog().points))throw Error('Counter trial source differs from the frozen reference');
  return origin;
}
export const openTrial=(root,options={})=>open(root,{...options,validate:validateTrial});
export function publishedFixture(root,active){
  const saved=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json')));
  if(active!=='counter-input-readonly-v1'||saved.revisionId!==active||saved.points!==2||saved.devices!==2||saved.controlTargets!==0||saved.publicationStatus!=='completed'||saved.readOnly!==true)throw Error('Counter trial differs from completed publication');
  return saved;
}
