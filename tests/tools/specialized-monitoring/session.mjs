import fs from 'node:fs';
import path from 'node:path';
export function validateTrial(manifest,config){
  let origin;try{origin=new URL(manifest.origin);}catch{throw Error('Invalid specialized trial origin');}
  const flags=['enabled','protocolEnabled','automaticProtocolEnabled','protocolReleaseEnabled'];
  if(manifest.schemaVersion!==1||manifest.scenarioProfile!=='specialized-monitoring'||manifest.purpose!=='simulation'||manifest.readOnly!==true||manifest.nodeId!=='specialized-monitor-node'||origin.hostname!=='127.0.0.1'||origin.protocol!=='http:'||origin.username||origin.password||origin.pathname!=='/'||origin.search||origin.hash||config.http?.listenAddress!=='127.0.0.1'||String(config.http?.port)!==origin.port||flags.some(key=>config.control?.[key]!==false)||Object.keys(config.control).some(key=>!flags.includes(key)))throw Error('Expected private read-only specialized trial with all four control switches disabled');
  const expected=['spec-security','spec-monitoring','spec-power'];
  if(!Array.isArray(manifest.channels)||manifest.channels.length!==3||new Set(manifest.channels.map(c=>c.port)).size!==3||expected.some(id=>!manifest.channels.some(c=>c.channelId===id))||manifest.channels.some(c=>!Number.isInteger(c.port)||c.port<1||c.port>65535||c.remoteAddress&&c.remoteAddress!=='127.0.0.1'))throw Error('Expected three private specialized IEC104 channels');
  return origin;
}
export function publishedFixture(root,activeRevisionId){
  const saved=JSON.parse(fs.readFileSync(path.join(root,'provisioned.json'),'utf8'));
  if(saved.schemaVersion!==1||saved.revisionId!==activeRevisionId||saved.points!==38||saved.devices!==9||saved.channels!==3||saved.alarms!==17||saved.controlTargets!==0||saved.publicationStatus!=='completed'||saved.purpose!=='simulation'||saved.readOnly!==true)throw Error('Published specialized fixture does not match its completed provisioning evidence');
  if(activeRevisionId==='specialized-monitor-readonly-v1')return saved;
  if(activeRevisionId!=='specialized-monitor-readonly-v2')throw Error('Unknown published specialized revision; refusing uncertain provisioning');
  const browser=JSON.parse(fs.readFileSync(path.join(root,'browser-publication.json'),'utf8'));
  if(browser.schemaVersion!==1||browser.scenarioProfile!=='specialized-monitoring'||browser.purpose!=='simulation'||browser.readOnly!==true||browser.projectId!=='default-project'||browser.previousRevisionId!=='specialized-monitor-readonly-v1'||browser.revisionId!==activeRevisionId||browser.publicationStatus!=='completed'||browser.publicationId!==saved.publicationId||browser.points!==38||browser.devices!==9||browser.channels!==3||browser.alarms!==17||browser.controlTargets!==0)throw Error('Browser publication is not bound to the known completed specialized revision');
  return saved;
}
export function requireInitialHistorySeed(root){
  const guards=['initial-history-seed.json','verified.json','acceptance.json','browser-publication.json','restart-before.json','restart-after.json'];
  if(guards.some(name=>fs.existsSync(path.join(root,name))))throw Error('Missing retained history after an existing seed or acceptance; refusing to seed over historical loss or uncertain initialization');
}
export async function openTrial(root,{bootstrap=false,validate=validateTrial}={}){
  const read=name=>JSON.parse(fs.readFileSync(path.join(root,name),'utf8'));
  const manifest=read('manifest.json'),config=read('server.json'),origin=validate(manifest,config);
  let cookie='',csrfToken='';
  const fetcher=async(url,options={})=>{
    const target=new URL(url,origin);
    if(target.origin!==origin.origin||target.username||target.password)throw Error('Trial requests must stay on its private loopback origin');
    const response=await fetch(target,{...options,headers:{...options.headers,Origin:origin.origin,...(cookie?{Cookie:cookie}:{})},signal:options.signal||AbortSignal.timeout(30000)});
    const raw=response.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session='));if(raw)cookie=raw.split(';')[0];return response;
  };
  const api=async(url,body,method='POST')=>{
    const response=await fetcher(url,body?{method,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)}:{});
    const result=await response.json();if(!response.ok){const error=Error(`${new URL(url,origin).pathname}: ${response.status} ${result.code||''}`);Object.assign(error,{status:response.status,code:result.code});throw error;}return result;
  };
  const access=bootstrap?read('secrets.json'):read('access.json'),changed=fs.existsSync(path.join(root,'password-changed'));
  const login=async password=>{const auth=await api('/api/v1/auth/login',{schemaVersion:'1',username:'admin',password});csrfToken=auth.csrfToken;return auth;};
  const auth=await login(bootstrap?(changed?access.loginPassword:access.bootstrapPassword):access.password);
  if(bootstrap&&auth.user.passwordChangeRequired){
    await api('/api/v1/auth/password',{schemaVersion:'1',currentPassword:access.bootstrapPassword,newPassword:access.loginPassword});
    fs.writeFileSync(path.join(root,'password-changed'),'1',{mode:0o600});await login(access.loginPassword);
  }
  return {manifest,api,fetcher,csrfToken,logout:()=>api('/api/v1/auth/logout',{schemaVersion:'1'})};
}
export async function until(read,check,timeoutMs=45000){
  const deadline=Date.now()+timeoutMs;
  while(Date.now()<deadline){const result=await read();if(check(result))return result;await new Promise(r=>setTimeout(r,250));}
  throw Error('Timed out waiting for specialized monitoring evidence');
}
export function writeEvidence(root,name,value){
  const target=path.join(root,name),temporary=target+'.tmp';fs.writeFileSync(temporary,JSON.stringify(value,null,2)+'\n',{mode:0o600});fs.renameSync(temporary,target);
}
