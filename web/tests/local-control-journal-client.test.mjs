import test from 'node:test';
import assert from 'node:assert/strict';
import {checkedControlJournalArchive,checkedControlJournalPreview,checkedControlJournalRecovery,
  createLocalControlJournalClient} from '../features/forwarding/local-control-journal-client.mjs';
const archive={schemaVersion:1,project:'local-project',exportedBy:'backup-user',eventsSha256:'f'.repeat(64),events:[]};
const preview={schemaVersion:1,sha256:'e'.repeat(64),commands:'4',unknownInterlocks:'2',active:false};
const recovered={schemaVersion:1,archivedCount:'4',active:false};

test('journal preview and recovery never accept active results or malformed counts',()=>{
  assert.deepEqual(checkedControlJournalArchive(archive),archive);
  assert.deepEqual(checkedControlJournalPreview(preview),preview);
  assert.deepEqual(checkedControlJournalRecovery(recovered),recovered);
  assert.throws(()=>checkedControlJournalArchive({...archive,settings:{}}));
  assert.throws(()=>checkedControlJournalPreview({...preview,unknownInterlocks:'5'}));
  assert.throws(()=>checkedControlJournalRecovery({...recovered,active:true}));
  assert.throws(()=>checkedControlJournalRecovery({...recovered,archivedCount:'1e3'}));
});
test('recovery binds exactly one preview digest and confirms historic restoration',async()=>{
  const calls=[];
  const client=createLocalControlJournalClient({csrfToken:'fixture',fetchImpl:async (path,opts)=>{
    calls.push({path,opts});return Response.json(path.endsWith('/backup')?archive:path.endsWith('/preview')?preview:recovered);
  }});
  await client.backup();
  const shown=await client.preview(archive);
  assert.throws(()=>client.recover(archive,'invalid'));
  assert.deepEqual(await client.recover(archive,shown.sha256),recovered);
  assert.equal(calls.length,3);
  assert.ok(calls.every(({path,opts})=>path.startsWith('/api/forward-local/v1/control-journal/')&&opts.credentials==='same-origin'&&opts.cache==='no-store'));
  assert.equal(calls[0].opts.method,'GET');assert.equal(calls[0].opts.headers['X-CSRF-Token'],undefined);
  assert.deepEqual(JSON.parse(calls[1].opts.body),{schemaVersion:1,archive});
  assert.equal(calls[2].opts.headers['X-CSRF-Token'],'fixture');
  assert.deepEqual(JSON.parse(calls[2].opts.body),{schemaVersion:1,archive,expectedSha256:preview.sha256,confirmation:'仅恢复历史'});
});
test('lost recovery is uncertain, lost preview is read-only, sensitive fields are not echoed',async()=>{
  const client=createLocalControlJournalClient({csrfToken:'fixture',fetchImpl:async()=>Response.json(
    {detail:'sensitive command data'},{status:503})});
  await assert.rejects(client.preview(archive),e=>!e.unknown&&!e.message.includes('sensitive'));
  await assert.rejects(client.recover(archive,preview.sha256),e=>e.unknown&&!e.message.includes('sensitive'));
  const corrupt=createLocalControlJournalClient({csrfToken:'fixture',fetchImpl:async()=>new Response(
    'sensitive command data',{status:200})});
  await assert.rejects(corrupt.recover(archive,preview.sha256),e=>e.unknown&&!e.message.includes('sensitive'));
});
