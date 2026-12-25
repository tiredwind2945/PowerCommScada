import {writeFileSync} from 'node:fs';
import {pathToFileURL} from 'node:url';
import assert from 'node:assert/strict';
import {buildScheme,suggestScheme,compileScheme} from '../../web/features/screens/scheme-compiler.mjs';
import {schemeDevices} from '../../web/features/screens/scheme-versions.mjs';
import {stationTemplate} from '../../web/features/screens/station-template.mjs';
import {planStationBook,measureStationBook,stationBookReview} from '../../web/features/screens/station-book.mjs';
import {pointTargets,schemeMatches,bulkPointChoices,withStandardPoints} from '../../web/features/screens/standard-points.mjs';

export function generateStationSplit(projectId='split-wiring-project') {
  const draft=buildScheme({stationId:'source',templateId:'double',feeders:[4,0],name:'原站双母线',version:2,
    incoming:true,pt:true,earth:true,transformer:'threeWindingTransformer',voltageV:110000,mediumV:35000,lowV:10000});
  const points=new Map(),equipment=[];
  const stations=['source','target'].map((stationId,i)=>({stationId,code:stationId,name:i?'临江站':'青溪站',description:''}));
  for (const {stationId} of stations) for (const {kind:category,code,label} of schemeDevices(draft)) {
    const equipmentId=stationId+'-'+code;
    const slots=[],pointBindings=[];
    if (code.startsWith('QF')) for (const [role,name,type,unit] of [
      ['position','开关位置','single_point',''],['current','电流','analog','A']]) {
      const pointId=equipmentId+'-'+role,slotId=stationId+'-'+role;
      slots.push({slotId,name,allowedPointTypes:[type],unit,required:true});
      pointBindings.push({bindingId:'bind-'+pointId,pointId,slotId});
      points.set(pointId,{pointId,name:code+' '+name,type,unit,nodes:['standard-node']});
    }
    const short={disconnector:code.endsWith('B')?'Ⅱ母隔离':code.endsWith('L')?'线路隔离':'Ⅰ母隔离',
      threeWindingTransformer:'主变',voltageTransformer:'PT',earthingSwitch:'接地'};
    equipment.push({stationId,category,equipmentId,code,areaId:'',name:code+' '+(short[category] || label),description:'',
      configurationStatus:'ready',attributeDefinitions:[],attributeValues:[],slots,pointBindings});
  }
  const base={schemaVersion:1,projectId,stations,areas:[],equipment};
  const resolved=suggestScheme(base,draft);
  for (const d of schemeDevices(resolved)) if (d.code.startsWith('QF'))
    d.slots=['position','current'].map(role=>({role,slotId:'source-'+role}));
  const {directory:original}=compileScheme(base,resolved);
  const template=stationTemplate(original,'source');
  const book=planStationBook(original,'target',{template,maxFeeders:2});
  const config=book.initialConfig;
  const rows=schemeMatches(book,'target',pointTargets(book),config,points);
  assert.equal(rows.length,8);
  const choices=bulkPointChoices(rows,bulkPointChoices(rows,config.choices),'normal');
  assert.equal(choices.size,8);
  const result=measureStationBook(withStandardPoints(book,'target',{...config,choices},points));
  const plan=stationBookReview({base:{directory:original,rowVersion:'1'},records:[],points,
    page:{complete:true,screens:[],projectId,revisionId:'draft',revisionRowVersion:'1'}},result);
  assert.deepEqual(plan.blockers,[]);
  const screens=plan.updated.map(r=>r.scene);
  assert.equal(screens.length,3);
  assert.equal(result.links.length,4);
  assert.equal(screens.flatMap(s=>s.elements).filter(e=>e.binding).length,8);
  assert.doesNotMatch(JSON.stringify(screens),/source-|青溪站|原站双母线/);
  return {original,directory:plan.candidate,screens,points:[...points.values()]};
}

if (process.argv[1] && import.meta.url===pathToFileURL(process.argv[1]).href)
  writeFileSync(process.argv[2],JSON.stringify(generateStationSplit()),{flag:'wx'});
