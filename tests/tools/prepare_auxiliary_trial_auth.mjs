// Private local integration fixture. Do not print credentials or session cookies.
import fs from 'node:fs';
import path from 'node:path';
const root=path.resolve(process.argv[2]||'runtime/auxiliary-creation-20261017');
const read=name=>JSON.parse(fs.readFileSync(path.join(root,name)));
const {origin}=read('ready.json'),secrets=read('secrets.json');let cookie='',csrfToken='';
async function api(url,body){const response=await fetch(origin+url,{method:'POST',headers:{Origin:origin,'Content-Type':'application/json','X-CSRF-Token':csrfToken,...(cookie?{Cookie:cookie}:{})},body:JSON.stringify(body)});const raw=response.headers.getSetCookie().find(s=>s.startsWith('__Secure-PowerCommSCADA-Session='));if(raw)cookie=raw.split(';')[0];const result=await response.json();if(!response.ok)throw Error(`${response.status} ${result.code}`);return result;}
const auth=await api('/api/v1/auth/login',{schemaVersion:'1',username:'admin',password:fs.existsSync(path.join(root,'password-changed'))?secrets.loginPassword:secrets.bootstrapPassword});csrfToken=auth.csrfToken;
if(auth.user.passwordChangeRequired){await api('/api/v1/auth/password',{schemaVersion:'1',currentPassword:secrets.bootstrapPassword,newPassword:secrets.loginPassword});fs.writeFileSync(path.join(root,'password-changed'),'1',{mode:0o600});}
fs.writeFileSync(path.join(root,'access.json'),JSON.stringify({url:origin+'/engineering',username:'admin',password:secrets.loginPassword}),{mode:0o600});
const renewed=await api('/api/v1/auth/login',{schemaVersion:'1',username:'admin',password:secrets.loginPassword});csrfToken=renewed.csrfToken;
await api('/api/v1/auth/logout',{schemaVersion:'1'});console.log('Private integration login prepared.');
