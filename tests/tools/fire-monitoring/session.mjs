import fs from 'node:fs';
import path from 'node:path';
export async function openTrial(root,{bootstrap=false}={}){
  const read=name=>JSON.parse(fs.readFileSync(path.join(root,name)));
  const manifest=read('manifest.json'),config=read('server.json');
  const origin=new URL(manifest.origin);
  if(manifest.scenarioProfile!=='fire-monitoring'||manifest.purpose!=='simulation'||manifest.readOnly!==true||origin.hostname!=='127.0.0.1'||origin.protocol!=='http:'||config.control?.enabled!==false||config.control?.protocolEnabled===true)throw Error('Expected private read-only fire trial');
  let cookie='',csrfToken='';
  const fetcher=async(url,options={})=>{
    const target=new URL(url,origin);
    if(target.origin!==origin.origin)throw Error('Trial requests must stay on its loopback origin');
    const response=await fetch(target,{...options,headers:{Origin:origin.origin,...options.headers,...(cookie?{Cookie:cookie}:{})},signal:options.signal||AbortSignal.timeout(30000)});
    const raw=response.headers.getSetCookie().find(v=>v.startsWith('__Secure-PowerCommSCADA-Session='));if(raw)cookie=raw.split(';')[0];return response;
  };
  const api=async(url,body,method='POST')=>{
    const response=await fetcher(url,body?{method,headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)}:{});
    const result=await response.json();if(!response.ok)throw Error(`${url}: ${response.status} ${result.code||''}`);return result;
  };
  const access=bootstrap?read('secrets.json'):read('access.json');
  const changed=fs.existsSync(path.join(root,'password-changed'));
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
  while(Date.now()<deadline){const result=await read();if(check(result))return result;await new Promise(r=>setTimeout(r,300));}
  throw Error('Timed out waiting for fire monitoring state');
}
export function writeEvidence(root,name,value){fs.writeFileSync(path.join(root,name),JSON.stringify(value,null,2)+'\n',{mode:0o600});}
