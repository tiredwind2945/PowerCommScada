'use strict';
// Authorization-only seed in the already owned disposable MySQL socket.
// No equipment, template, revision, channel, point, policy or runtime SQL.
const assert=require('node:assert/strict'),fs=require('node:fs'),path=require('node:path');
const {spawnSync}=require('node:child_process');
module.exports=async function seed(){
 const socket=process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_SOCKET,database=process.env.POWERCOMMSCADA_TEST_MYSQL_DATABASE;
 assert.equal(database,'powercommscada');assert.ok(socket&&path.isAbsolute(socket)&&fs.statSync(socket).isSocket());
 assert.equal(process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_USERNAME,'root');assert.equal(process.env.POWERCOMMSCADA_TEST_ADMIN_MYSQL_PASSWORD,'');
 assert.ok(process.env.POWERCOMM_TEST_MIGRATE_EXECUTABLE);assert.ok(process.env.POWERCOMM_TEST_SCADA_EXECUTABLE);
 const sql=fs.readFileSync(path.join(__dirname,'./seed.sql'),'utf8');
 const child=spawnSync(process.env.POWERCOMM_TEMPLATE_CROSS_MYSQL||'/usr/bin/mysql',['--no-defaults','--protocol=SOCKET','--socket='+socket,'--user=root','--database='+database,'--batch','--skip-column-names'],{input:sql,encoding:'utf8',timeout:15000,env:{...process.env,MYSQL_PWD:''}});
 assert.equal(child.status,0,'authorization-only seed must succeed once; no retry: '+(child.stderr||'').slice(0,300));
 const proof=JSON.parse(child.stdout.trim());assert.equal(proof.targetProjectId,'template-reuse-target');assert.equal(proof.targetStatus,'pending_activation');assert.equal(proof.targetActiveRevision,null);assert.equal(proof.bindingPolicy,'exact_v1');assert.equal(proof.targetRevisions,0);assert.equal(proof.targetDirectories,0);
 const target=path.join(process.env.POWERCOMM_TEMPLATE_CROSS_OUTPUT,'seed-proof.json');fs.writeFileSync(target,JSON.stringify(proof,null,2)+'\n',{mode:0o600,flag:'wx'});
};
