import test from 'node:test';
import assert from 'node:assert/strict';
import {drawingFolderSelection,appendDrawingFolder} from '../features/auxiliary/engineering/drawing-folder.mjs';
import {placeAuxiliaryEquipment} from '../features/screens/engineering/cad-engineering.mjs';
import {createScene} from '../features/screens/model.mjs';
const pdf=name=>new File(['%PDF-1.4\n original drawing\n%%EOF\n'],name);
test('folder inventories PDFs only and rejects ambiguity and capacity before uploads',()=>{
 const selected=drawingFolderSelection([pdf('b.PDF'),new File(['a'],'readme.txt'),pdf('a.pdf')]);
 assert.deepEqual(selected.selected.map(f=>f.name),['a.pdf','b.PDF']);assert.deepEqual(selected.ignored,['readme.txt']);
 assert.throws(()=>drawingFolderSelection([pdf('x.pdf'),pdf('x.pdf')]),/同名/);
 assert.throws(()=>drawingFolderSelection(Array.from({length:33},(_,i)=>pdf(i+'.pdf'))),/32/);
 assert.throws(()=>drawingFolderSelection([{name:'x.pdf',size:128*1024*1024+1}]),/容量/);
 assert.throws(()=>drawingFolderSelection([new File(['x'],'a.txt')]),/没有 PDF/);
});
test('folder append retains original identities, point configuration and unchanged PDF without reupload',async()=>{
 const state={setup:{schemaVersion:1,projectId:'p',scheme:'auxiliary',sources:[{channelId:'channel',files:[]}],drawings:[],resolutions:{},generated:{private:true}}};
 let uploads=0;const client={uploadPdf:async()=>{uploads++;return {uploadId:'upload-1'};}};
 const first=await appendDrawingFolder(state,[pdf('floor.pdf')],client,()=>true);
 assert.equal(uploads,1);assert.deepEqual(first.sources,state.setup.sources);assert.equal(first.generated,undefined);assert.equal(state.setup.drawings.length,0);
 const saved={...first,drawings:first.drawings.map(({uploadId,...file})=>({...file,size:pdf('floor.pdf').size}))};
 const again=await appendDrawingFolder({setup:saved},[pdf('floor.pdf')],client,()=>true);
 assert.equal(uploads,1);assert.deepEqual(again,saved);
 await assert.rejects(appendDrawingFolder({setup:saved},[pdf('floor.pdf')],client,()=>false),/切换/);
});
test('auxiliary manual positioning retains device binding authority and refuses cross-station markers',()=>{
 const scene=createScene('p','s','位置图','blank');scene.elements=[];
 scene.cadBackground={schemaVersion:1,sourceFileId:'f',sourceSha256:'a'.repeat(64),sourceName:'floor.pdf',stationId:'station',areaId:'',unitsConfirmed:true,transform:{scale:1,offsetX:0,offsetY:100},plan:{schemaVersion:1,units:'relative',bounds:[0,0,100,100],layers:[{name:'wall',count:1}],segments:[{a:[0,0],b:[100,100],layer:'wall'}],polygons:[],texts:[],warnings:[]}};
 const device={equipmentId:'device',stationId:'station',pointBindings:Array.from({length:40},(_,i)=>({pointId:'p'+i}))};
 const next=placeAuxiliaryEquipment(scene,device,{x:30,y:40});
 assert.equal(next.elements.length,1);assert.equal(next.elements[0].placementStatus,'manual');assert.equal(next.elements[0].binding,undefined);assert.equal(scene.elements.length,0);
 assert.throws(()=>placeAuxiliaryEquipment(scene,{...device,stationId:'other'},{x:1,y:1}),/同一站点/);
});
