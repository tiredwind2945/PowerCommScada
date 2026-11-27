import test from 'node:test';
import assert from 'node:assert/strict';
import {createPdfLocationWorkflow,validateLocationReport} from '../features/auxiliary/engineering/pdf-location-workflow.mjs';
import {createScene} from '../features/screens/model.mjs';
import {placeAuxiliaryEquipment} from '../features/screens/engineering/cad-engineering.mjs';
function report(){
 let scene=createScene('review','floor','一层','blank');scene.elements=[];
 scene.cadBackground={schemaVersion:1,sourceFileId:'pdf-1',sourceSha256:'a'.repeat(64),sourceName:'floor.pdf',stationId:'station',areaId:'',unitsConfirmed:true,transform:{scale:1,offsetX:0,offsetY:100},plan:{schemaVersion:1,units:'relative',bounds:[0,0,100,100],layers:[{name:'wall',count:1}],segments:[{a:[0,0],b:[100,100],layer:'wall'}],polygons:[],texts:[],warnings:[]}};
 scene=placeAuxiliaryEquipment(scene,{equipmentId:'device',stationId:'station',code:'TT09',pointBindings:[]},{x:30,y:40});scene.elements[0].placementStatus='automatic';
 return {ready:true,generationKind:'auxiliary_locations',planSha256:'a'.repeat(64),planToken:'b'.repeat(64),planCreatedAtUtc:'2026-11-27T02:00:00Z',locationAnalysis:{stationId:'station',pages:[{fileId:'pdf-1',page:1,screenId:'floor',name:'一层',preview:scene}],equipment:[{equipmentId:'device',name:'TT09',pointCount:4,status:'matched',screenId:'floor',label:'TT09'}],matched:1,preserved:0,pending:0}};
}
const state=()=>({revisionId:'draft',revisionRowVersion:'9007199254740997',setupRowVersion:'2',setup:{schemaVersion:1,projectId:'review',scheme:'auxiliary',sources:[],drawings:[],resolutions:{}}});
test('preview never generates; explicit generation carries the same station, page subset, signed plan and versions',async()=>{
 const calls=[],info=state();let current=structuredClone(info);
 const client={plan:async f=>{calls.push(['plan',f]);return report();},generate:async f=>{calls.push(['generate',f]);current={...current,revisionRowVersion:'9007199254740998',setupRowVersion:'3'};return {revisionId:'draft',revisionRowVersion:current.revisionRowVersion,setupRowVersion:'3'};},read:async()=>current};
 const workflow=createPdfLocationWorkflow({client,projectId:'review'});
 const preview=await workflow.preview(info,{stationId:'station',pages:[{fileId:'pdf-1',page:1}]});assert.deepEqual(calls.map(c=>c[0]),['plan']);
 await workflow.generate(preview);assert.equal(calls[1][1].stationId,'station');assert.deepEqual(calls[1][1].locationPages,[{fileId:'pdf-1',page:1}]);assert.equal(calls[1][1].expectedRevisionRowVersion,info.revisionRowVersion);assert.equal(calls[1][1].planToken,preview.plan.planToken);
});
test('PDF original is saved and read back before planning; confirmed state survives later preview failure',async()=>{
 const calls=[],initial=state();let savedState;
 const client={uploadPdf:async()=>{calls.push('upload');return {uploadId:'upload-1'};},save:async f=>{calls.push('save');savedState={...initial,setup:f.setup,revisionRowVersion:'9007199254740998',setupRowVersion:'3'};return {...savedState};},read:async()=>{calls.push('read');return savedState;},plan:async f=>{calls.push('plan');assert.equal(f.expectedSetupRowVersion,'3');throw Error('解析服务暂不可用');}};
 let confirmed=null;const flow=createPdfLocationWorkflow({client,projectId:'review',onSaved:s=>confirmed=s});
 await assert.rejects(flow.preview(initial,{stationId:'station',files:[new File(['%PDF-1.4\noriginal\n%%EOF\n'],'floor.pdf')]}),/暂不可用/);
 assert.deepEqual(calls,['upload','save','read','plan']);assert.equal(confirmed,savedState);assert.equal(initial.setup.drawings.length,0);
});
test('stale scope stops generation and pending original-operation recovery never issues another write',async()=>{
 let current=true,writes=0;const receipt={revisionId:'draft',revisionRowVersion:'9007199254740998',setupRowVersion:'3'};
 const client={plan:async()=>report(),generate:async()=>{writes++;throw Object.assign(Error('原操作待核验'),{operationId:'original-op'});},recoverOperation:async options=>{assert.equal(options.retain,true);return receipt;},read:async()=>({...state(),...receipt}),acknowledgeOperation:async r=>assert.equal(r,receipt)};
 const flow=createPdfLocationWorkflow({client,projectId:'review',isCurrent:()=>current}),preview=await flow.preview(state(),{stationId:'station'});
 current=false;await assert.rejects(flow.generate(preview),/切换/);assert.equal(writes,0);current=true;await assert.rejects(flow.generate(preview),/待核验/);await flow.recover();assert.equal(writes,1);
});
test('preview rejects mismatched station, invalid geometry, duplicate pages and counts or positions without evidence',()=>{
 const scope={projectId:'review',stationId:'station'};assert.equal(validateLocationReport(report(),scope).matched,1);
 const mutations=[p=>p.locationAnalysis.stationId='other',p=>p.locationAnalysis.pages[0].preview.width=-1,p=>p.locationAnalysis.pages.push(p.locationAnalysis.pages[0]),p=>p.locationAnalysis.matched=2,p=>p.locationAnalysis.pages[0].preview.elements=[],p=>p.locationAnalysis.pages[0].preview.elements[0].placementStatus='provisional'];
 for(const mutate of mutations){const p=report();mutate(p);assert.throws(()=>validateLocationReport(p,scope),/无法核验/);}
});
