import test from 'node:test';
import assert from 'node:assert/strict';
import {findTransformerSymbols,collectorRowsFromSymbols} from '../features/screens/collector-image.mjs';
import {generateCollectorPack} from '../features/screens/collector-generator.mjs';
import {planCollectorEquipment} from '../features/screens/collector-equipment.mjs';

function drawing(centres=[]){
 const width=240,height=160,data=new Uint8ClampedArray(width*height*4).fill(255);
 for(const [x,y] of centres)for(const cy of [y-6,y+6])for(let t=0;t<1000;t++){
  const a=t*Math.PI*2/1000,xx=Math.round(x+11*Math.cos(a)),yy=Math.round(cy+11*Math.sin(a)),i=(yy*width+xx)*4;
  data[i]=data[i+1]=data[i+2]=0;
 }
 return {width,height,data};
}
test('offline recognition finds repeated double-circle symbols and generates an unbound sample',()=>{
 const symbols=findTransformerSymbols(drawing([[50,75],[115,75],[180,75]]));
 assert.equal(symbols.length,3);assert.ok(symbols[0].x<symbols[1].x&&symbols[1].x<symbols[2].x);
 const rows=collectorRowsFromSymbols(symbols);
 assert.deepEqual(rows.map(row=>row.code),['设备1','设备2','设备3']);
 const directory={schemaVersion:1,projectId:'project-1',stations:[],areas:[],equipment:[]};
 assert.deepEqual(planCollectorEquipment(directory,'测试站',rows).rows.map(row=>row.code),['设备1','设备2','设备3']);
 const pack=generateCollectorPack({projectId:'project-1',prefix:'image',stationName:'测试站',rows,source:'sample'});
 assert.equal(pack.scenes[0].collector.devices.length,3);
 assert.ok(pack.scenes[0].elements.every(e=>!e.binding&&!e.equipmentId));
 assert.ok(pack.issues.some(x=>x.includes('样板不能发布')));
});
test('blank image does not manufacture devices and invalid input is rejected',()=>{
 assert.deepEqual(findTransformerSymbols(drawing()),[]);
 assert.throws(()=>collectorRowsFromSymbols([]));
 assert.throws(()=>findTransformerSymbols({width:900,height:900,data:[]}));
});
