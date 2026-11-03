import {createElement, createScene, validateScene} from './model.mjs';
import {collectorReadiness} from './collector.mjs';
const roles = ['isolator','lv1','lv2','out1','out2'];
export const collectorRoles = Object.freeze({isolator:'高压刀闸',lv1:'低压一开关',lv2:'低压二开关',out1:'出线一开关',out2:'出线二开关'});
export const collectorMetrics = Object.freeze({voltage:['电压','kV'],current:['电流','A'],activePower:['有功功率','kW'],reactivePower:['无功功率','kvar']});
const validId = value => typeof value === 'string' && /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/.test(value);
export function sampleCollectorRows() {
  return Array.from({length:32},(_,i)=>({key:`device-${i+1}`,code:`${i<16?'A':'B'}${String(i%16+1).padStart(2,'0')}`,line:`${i<16?'A':'B'}集电线路`,branchBox:`F${i<16?'01':'02'}`,equipmentId:'',variant:'dual',bindings:{},notApplicable:[]}));
}
// RFC4180 subset, bounded and literal: no formulas, name-based binding or inference.
export function parseCollectorCsv(source) {
  if (typeof source !== 'string' || new TextEncoder().encode(source).length > 1048576) throw new Error('CSV最多1MiB');
  const rows=[], cells=[]; let cell='', quoted=false, ended=false;
  source=source.replace(/^\uFEFF/,'');
  for(let i=0;i<=source.length;i++) {
    const c=source[i];
    if(quoted){if(c===undefined)throw new Error('CSV引号未闭合');if(c==='"'){if(source[i+1]==='"'){cell+='"';i++;}else{quoted=false;ended=true;}}else cell+=c;continue;}
    if(c==='"'){if(cell||ended)throw new Error('CSV引号位置无效');quoted=true;continue;}
    if(c===','||c==='\n'||c==='\r'||c===undefined){cells.push(cell);cell='';ended=false;if(c!==','){if(c==='\r'&&source[i+1]==='\n')i++;if(cells.some(Boolean))rows.push(cells.splice(0));else cells.length=0;}continue;}
    if(ended)throw new Error('CSV引号后含多余字符');cell+=c;
  }
  const columns=['key','code','line','branchBox','equipmentId','variant','role','nodeId','pointId','openValue','closedValue','notApplicable'];
  if(JSON.stringify(rows.shift())!==JSON.stringify(columns))throw new Error(`CSV表头必须为 ${columns.join(',')}`);
  if(rows.length>4096)throw new Error('CSV超过4096条映射');
  const devices=new Map();
  for(const cells of rows){if(cells.length!==columns.length)throw new Error('CSV列数不匹配');const r=Object.fromEntries(columns.map((k,i)=>[k,cells[i].trim()]));
    const base={key:r.key,code:r.code,line:r.line,branchBox:r.branchBox,equipmentId:r.equipmentId,variant:r.variant};
    let d=devices.get(r.key);if(!d){d={...base,bindings:{},notApplicable:[]};devices.set(r.key,d);}else if(Object.keys(base).some(k=>base[k]!==d[k]))throw new Error(`设备${r.key}的重复配置不一致`);
    if(!r.role){if(r.nodeId||r.pointId||r.openValue||r.closedValue||r.notApplicable)throw new Error('未指定角色');continue;}
    if(![...roles,...Object.keys(collectorMetrics)].includes(r.role)||d.bindings[r.role]||d.notApplicable.includes(r.role))throw new Error('角色无效或重复');
    if(r.notApplicable==='true'){if(r.nodeId||r.pointId)throw new Error('不适用槽不能绑定点');d.notApplicable.push(r.role);continue;}
    if(r.notApplicable&&r.notApplicable!=='false')throw new Error('notApplicable仅接受true/false');
    if(!validId(r.nodeId)||!validId(r.pointId))throw new Error('点或节点ID无效');
    const metric=collectorMetrics[r.role];const states=[];
    if(!metric){if(!r.openValue||!r.closedValue||r.openValue===r.closedValue)throw new Error('必须分别指定分/合原始值');states.push({value:r.openValue,label:'分',color:'#16803c',meaning:'open'},{value:r.closedValue,label:'合',color:'#c62828',meaning:'closed'});}
    d.bindings[r.role]={nodeId:r.nodeId,pointId:r.pointId,property:metric?'value':'state',unit:metric?.[1]||'',decimals:metric?2:0,states};
  }
  return [...devices.values()];
}
export function generateCollectorPack({projectId,prefix,stationName,rows,source='configured'}) {
  if(!validId(projectId)||!validId(prefix)||prefix.length>44||!stationName?.trim()||stationName.length>96||!Array.isArray(rows)||!rows.length||rows.length>512)throw new Error('工程、画面前缀、站名或设备数量无效');
  const keys=new Set(),names=new Set(),groups=[];
  for(const r of rows){if(!validId(r.key)||keys.has(r.key)||!r.code?.trim()||r.code.length>32||!r.line?.trim()||r.line.length>64||typeof r.branchBox!=='string'||r.branchBox.length>64||r.equipmentId&&!validId(r.equipmentId)||!['single','dual'].includes(r.variant))throw new Error('设备编号、身份、线路或组件类型无效');keys.add(r.key);const name=JSON.stringify([r.line.trim(),r.code.trim()]);if(names.has(name))throw new Error(`同线路设备编号重复：${r.line} / ${r.code}`);names.add(name);
    for(const role of Object.keys(r.bindings||{}))if(![...roles,...Object.keys(collectorMetrics)].includes(role)||r.notApplicable?.includes(role)||(r.variant==='single'&&['lv2','out2'].includes(role)))throw new Error(`${r.code}：绑定角色${role}不适用于当前组件，不会静默丢弃映射`);
    let g=groups.find(g=>g.line===r.line);if(!g){g={line:r.line,rows:[]};groups.push(g);}g.rows.push(r);
  }
  const segments=groups.flatMap(g=>Array.from({length:Math.ceil(g.rows.length/16)},(_,i)=>({line:g.line,part:i+1,total:Math.ceil(g.rows.length/16),rows:g.rows.slice(i*16,i*16+16)})));
  const scenes=[];
  for(let p=0;p<segments.length;p+=2){const screenId=`${prefix}-${p/2+1}`;const scene={...createScene(projectId,screenId,`${stationName} · 集电线路 ${p/2+1}`),width:1920,height:930,background:'#f2f4f3',gridSize:10};
    scene.collector={schemaVersion:1,stationName,source,devices:[],requiredElementIds:[],generation:{schemaVersion:1,templateVersion:1,rows:[]}};
    let sequence=0;
    const add=(kind,x,y,w,h,props={})=>{const e={...createElement(kind,x,y),id:`e-${++sequence}`,width:w,height:h,layer:sequence,stroke:'#334155',...props};scene.elements.push(e);return e;};
    const line=(x,y,w,h,groupId)=>add('wire',x,y,Math.max(w,1),Math.max(h,1),{points:[{x:0,y:0},{x:w,y:h}],stroke:'#9a7614',...(groupId?{groupId}:{})});
    add('text',26,12,1600,38,{text:`${stationName} · ${source==='sample'?'隔离样板 / 未绑定现场':'集电线路监视'}`});
    segments.slice(p,p+2).forEach((seg,rowIndex)=>{const segmentIndex=p+rowIndex; const continuation=[seg.part>1?`接第${Math.floor((segmentIndex-1)/2)+1}页`:null,seg.part<seg.total?`续第${Math.floor((segmentIndex+1)/2)+1}页`:null].filter(Boolean).join(" · ");const y=72+rowIndex*416;
      add('text',26,y,1700,32,{text:`${seg.line}${seg.total>1?` · 第${seg.part}/${seg.total}段（${continuation}）`:''}`,stroke:'#9a3412'});
      line(62,y+76,1798,0);let branch='';
      seg.rows.forEach((r,i)=>{const x=50+i*114,groupId=`g-${rowIndex}-${i}`;
        if(r.branchBox!==branch){branch=r.branchBox;if(branch){add('rectangle',x,y+34,104,36,{text:'',fill:'none',stroke:'#385b7c'});add('text',x+4,y+37,96,28,{text:branch,stroke:'#385b7c'});}}
        line(x+40,y+76,0,30,groupId);
        const device={key:r.key,code:r.code,line:r.line,branchBox:r.branchBox,groupId,anchorId:'',detailElementIds:[]};
        const bind=(e,role)=>{const metric=collectorMetrics[role];e.bindingSlot={key:`${groupId}-${role}`,label:`${r.code} ${metric?.[0]||collectorRoles[role]}`,property:metric?'value':'state',unit:metric?.[1]||'',decimals:metric?2:0};if(r.bindings?.[role])e.binding=structuredClone(r.bindings[role]);scene.collector.requiredElementIds.push(e.id);};
        if(!r.notApplicable?.includes('isolator')){const e=add('disconnector',x+25,y+106,30,54,{groupId});bind(e,'isolator');}else line(x+40,y+106,0,54,groupId);
        line(x+40,y+160,0,10,groupId);
        const anchor=add(r.variant==='dual'?'threeWindingTransformer':'transformer',x+8,y+170,66,80,{groupId,...(r.equipmentId?{equipmentId:r.equipmentId}:{})});device.anchorId=anchor.id;
        add('text',x,y+255,106,30,{text:r.code,groupId,stroke:'#163b68'});
        for(const [side,rs] of (r.variant==='dual'?[[20,['lv1','out1']],[60,['lv2','out2']]]:[[40,['lv1','out1']]])){
          line(x+side,y+242,0,46,groupId);
          rs.forEach((role,k)=>{if(r.notApplicable?.includes(role)){line(x+side,y+288+k*52,0,52,groupId);return;}const e=add('breaker',x+side-12,y+288+k*52,24,48,{groupId});bind(e,role);});
        }
        for(const role of Object.keys(collectorMetrics)){if(r.notApplicable?.includes(role))continue;const e=add('value',x,y+390,100,24,{text:'—',groupId});bind(e,role);device.detailElementIds.push(e.id);}
        scene.collector.devices.push(device);scene.collector.generation.rows.push({key:r.key,variant:r.variant,notApplicable:[...new Set([...(r.notApplicable||[]),...(r.variant==='single'?['lv2','out2']:[])])]});
      });
    });
    const errors=validateScene(scene);if(errors.length)throw new Error(errors[0]);scenes.push(scene);
  }
  if(scenes.length>16)throw new Error('一次最多生成16张画面，请分批制图');
  return {templateId:'collector',homeScreenId:scenes[0].screenId,scenes,issues:scenes.flatMap(collectorReadiness)};
}
export const collectorCsvHeader='key,code,line,branchBox,equipmentId,variant,role,nodeId,pointId,openValue,closedValue,notApplicable';
