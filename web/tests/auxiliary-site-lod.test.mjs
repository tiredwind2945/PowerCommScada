import test from 'node:test';
import assert from 'node:assert/strict';
import {validateSiteGlb,validateSiteViewport,verifiedSiteGlb} from '../features/auxiliary/spatial/site-glb.mjs';
import {siteLevels} from '../features/auxiliary/spatial/site-lod.mjs';
import {largeSiteGlb} from './auxiliary-site-large.fixture.mjs';

test('a complete 100 MiB indexed GLB is valid at the inclusive byte limit',()=>{
  const bytes=largeSiteGlb();
  assert.equal(bytes.byteLength,100*1024*1024);
  assert.equal(Math.ceil(bytes.byteLength/3)*4,139810136);
  validateSiteGlb(bytes);
  const view=new DataView(bytes),bin=28+view.getUint32(12,true);
  view.setUint32(bytes.byteLength-4,2550000,true);
  assert.throws(()=>validateSiteViewport(bytes),/索引越界/);
  view.setUint32(bytes.byteLength-4,2549998,true);
  view.setFloat32(bin+2550000*32-4,NaN,true);
  assert.throws(()=>validateSiteGlb(bytes),/顶点数据/);
});

test('the viewport rechecks container and resource limits even for inspected buffers',()=>{
  const invalid=new ArrayBuffer(48);
  assert.throws(()=>validateSiteViewport(verifiedSiteGlb(invalid)),/文件头/);
});

const main={sha256:'main',far:{sha256:'overview'},zones:[{id:'a',sha256:'a',far:{sha256:'a-far'}},{id:'b',sha256:'b'}]};
function scene(asset=main,read=async item=>item.sha256){
  const requests=[],displayed=[],invalid=[],states=[];
  const controller=new AbortController();
  const api=siteLevels({asset,signal:controller.signal,
    load(item,{signal}){requests.push(item.sha256);return read(item,signal);},
    display:bytes=>displayed.push(bytes),onInvalid:error=>invalid.push(error.status),onState:state=>states.push(state),
  });
  return {api,controller,requests,displayed,invalid,state:()=>states.at(-1)};
}

test('the selected scene alone loads, with distance hysteresis and manual override',async()=>{
  const {api,requests,displayed}=scene(main.zones[0]);
  await api.open();
  await api.distance(.7);
  assert.deepEqual(requests,['a-far']);
  await api.distance(.6);
  await api.distance(.8);
  assert.deepEqual(displayed,['a-far','a']);
  await api.distance(1);
  await api.mode('far');
  await api.distance(.3);
  assert.deepEqual(requests,['a-far','a','a-far']);
  await api.mode('auto');
  await api.mode('detail');
  await api.distance(1);
  assert.deepEqual(requests,['a-far','a','a-far','a']);
  await api.mode('auto');
  assert.deepEqual(displayed,['a-far','a','a-far','a','a-far']);
  const single=scene(main.zones[1]);
  await single.api.open();
  await single.api.distance(.1);
  await single.api.distance(1);
  assert.deepEqual(single.requests,['b']);
});

test('returning to the displayed level or changing scene aborts old requests and ignores late replies',async()=>{
  let finish,signal;
  const {api,controller,displayed,state}=scene(main,(item,current)=>{
    if(item===main.far)return 'overview';
    signal=current;
    return new Promise(resolve=>{finish=resolve;});
  });
  await api.open();
  const zoom=api.distance(.3);
  assert.equal(state().loading,true);
  await api.distance(1);
  assert.equal(signal.aborted,true);
  finish('stale');await zoom;
  assert.equal(state().loading,false);
  const pending=api.mode('detail');
  controller.abort();
  assert.equal(signal.aborted,true);
  finish('stale');await pending;
  assert.deepEqual(displayed,['overview']);
});

test('transient errors allow explicit retry and loss of access invalidates the manifest',async()=>{
  let fault=503;
  const {api,invalid,state,requests}=scene(main,item=>{
    if(fault&&item===main)throw Object.assign(Error('读取失败'),{status:fault});
    return item.sha256;
  });
  await api.open();
  await api.distance(.4);
  assert.equal(state().displayed,'far');
  assert.equal(state().failure,'读取失败');
  await api.distance(.3);
  assert.deepEqual(requests,['overview','main']);
  fault=0;
  await api.open();
  assert.equal(state().failure,'');
  assert.equal(state().displayed,'detail');
  await api.distance(1);
  fault=403;
  await api.distance(.4);
  assert.deepEqual(invalid,[403]);
});
