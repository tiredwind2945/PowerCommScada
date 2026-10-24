import {readFileSync} from 'node:fs';
import {defaultClientSettings} from '../../web/shared/channel-ui/model.mjs';
export function templatePolicyFixture(){
 const directory=JSON.parse(readFileSync(new URL('./equipment-card-template.json',import.meta.url)));
 const context={projectId:directory.projectId,revisionId:'draft',actorUserId:'engineer',epoch:1,refreshVersion:0,visible:true,editable:true,csrfToken:'fixture'};
 const state={version:'5',directory,point:{id:'alarm-point',name:'保留点名',type:'single_point',unit:'',rowVersion:'1',historyPolicy:null,
  inputs:[{bindingId:'source-binding',channelId:'input',ioa:200,typeId:1,enabled:true}]},
  channel:{id:'input',nodeId:'node-1',protocol:'iec104',roleLabel:'采集',enabled:true,rowVersion:'1',settings:{...defaultClientSettings(),remoteAddress:'127.0.0.1'}},rules:[],writes:[]};
 const clients={
  equipment:{draft:async()=>structuredClone({revisionRowVersion:state.version,rowVersion:'2',directory:state.directory})},
  alarms:{draft:async()=>structuredClone({revisionRowVersion:state.version,rules:state.rules}),save:async(rule,enabled,expectedRow,expectedRev)=>{
   state.writes.push({mode:'alarm',rule:structuredClone(rule),enabled,expectedRow,expectedRev});
   const record={rule:structuredClone(rule),enabled,rowVersion:String(BigInt(expectedRow)+1n)};
   state.rules=state.rules.filter(r=>r.rule.ruleId!==rule.ruleId).concat(record);state.version=String(BigInt(state.version)+1n);
   return {revisionRowVersion:state.version,record};
  }},
  points:{list:async()=>structuredClone({revisionRowVersion:state.version,points:[state.point],nextAfterPointId:null}),save:async(revision,expectedRev,candidate,editing)=>{
   state.writes.push({mode:'history',revision,expectedRev,candidate:structuredClone(candidate),editing});
   state.point={...structuredClone(candidate),rowVersion:String(BigInt(candidate.rowVersion)+1n)};state.version=String(BigInt(state.version)+1n);return structuredClone(state.point);
  }},channels:{list:async()=>structuredClone({revisionRowVersion:state.version,channels:[state.channel],nextAfterChannelId:null})}
 };
 const memory=new Map(),storage={getItem:k=>memory.get(k)??null,setItem:(k,v)=>memory.set(k,v),removeItem:k=>memory.delete(k)};
 return {context,state,clients,storage,memory,device:directory.equipment[0]};
}
