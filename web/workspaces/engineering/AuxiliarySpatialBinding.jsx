import React,{useId,useRef,useState} from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {moduleFor} from '../../features/auxiliary/model.mjs';
import {projectDeviceCard} from '../../features/auxiliary/device-cards/projection.mjs';
import {sceneModel} from '../../features/auxiliary/spatial/scene-placements.mjs';
import {SpatialView} from '../../features/auxiliary/spatial/SpatialView.jsx';
import {spatialBinding,spatialCurrent,spatialLabel,spatialOptions,spatialScene} from '../../features/equipment/auxiliary-spatial.mjs';

export function AuxiliarySpatialBinding({device,directory,scope,editable,onChange}){
  const [dialog,setDialog]=useState(null);
  const trigger=useRef(null);
  const scene=spatialScene(device),options=spatialOptions(device),binding=device.auxiliarySpatial;
  const automatic=!binding&&sceneModel({name:device.name,module:moduleFor(device),card:projectDeviceCard(device,[])});
  if(!binding&&!options.length&&!automatic)return null;
  const current=spatialCurrent(device);
  const label=binding&&(spatialLabel(binding.instanceId,binding.sceneId)||binding.instanceId);
  const status=automatic?'自动关联 · 示意摆放':!binding?'未关联':current?'已关联':
    !options.length?'设备类型不再支持三维关联，请解除关联':
    binding.sceneId!==scene.id||!options.some(item=>item.id===binding.instanceId)?'设备类型不匹配，请更换或解除关联':
    binding.stationId!==device.stationId?'所属站点已变更，需重新确认':'模型已更新，原关联失效，需重新确认';
  const subject=directory.stations.find(station=>station.stationId===device.stationId)?.name;
  const name=[subject,device.name||'未命名设备'].filter(Boolean).join(' / ');
  function open(action,event){
    setDialog({action,scope,device,editable,opener:event.currentTarget});
  }
  function close(){
    setDialog(null);
    requestAnimationFrame(()=>(dialog.opener.isConnected?dialog.opener:trigger.current)?.focus({preventScroll:true}));
  }
  // A draft reload or permission change invalidates a pending confirmation.
  const active=dialog&&dialog.scope===scope&&(!dialog.editable||dialog.device===device);
  const canApply=editable&&dialog?.editable;
  function apply(next){
    if(!active||!canApply)return;
    onChange(item=>{
      if(next)return {...item,auxiliarySpatial:next};
      const copy={...item};
      delete copy.auxiliarySpatial;
      return copy;
    });
    close();
  }
  return <div className="ae-spatial-row">
    <strong>{scene?.label}三维模型</strong>
    <span role="status" className={binding&&!current?'ae-amber':''}>{binding&&`${label} · v${binding.sceneVersion} · `}{status}</span>
    {scene&&<button type="button" ref={trigger} onClick={event=>open('preview',event)}>
      {!editable?'查看模型':!binding?'指定固定模型':current?'查看或更换':'核对关联'}
    </button>}
    {binding&&editable&&<button type="button" onClick={event=>open('remove',event)}>解除关联</button>}
    {active&&(dialog.action==='remove'?<Dialog title="解除三维关联" className="ae-spatial-dialog" onClose={close}
      footer={<><button type="button" onClick={close}>取消</button>
        <button type="button" className="ae-primary" disabled={!canApply} onClick={()=>apply(null)}>确认解除</button></>}>
      <p>解除「{name}」与「{label}」的三维关联？保存草稿并发布后生效，测点绑定和二维位置保持不变。</p>
    </Dialog>:scene&&<BindingPreview key={scene.id} scene={scene} device={device} directory={directory} options={options} name={name}
      editable={canApply&&options.length>0} current={current} status={status} onClose={close} onApply={apply}/>)}
  </div>;
}

function BindingPreview({scene,device,directory,options,name,editable,current,status,onClose,onApply}){
  const binding=device.auxiliarySpatial;
  const [picked,setPicked]=useState(binding?.sceneId===scene.id?binding.instanceId:'');
  const [failure,setFailure]=useState('');
  const hint=useId();
  const candidate=options.find(item=>item.id===picked);
  const next=candidate&&spatialBinding(device,picked);
  // Stale bindings still reserve their instance until explicitly removed.
  const owner=id=>directory.equipment.find(item=>item.equipmentId!==device.equipmentId
    &&item.auxiliarySpatial?.sceneId===scene.id&&item.auxiliarySpatial.instanceId===id
    &&item.auxiliarySpatial.stationId===device.stationId);
  const occupied=candidate&&owner(picked);
  const same=binding?.sceneId===scene.id&&binding.instanceId===picked;
  const pickedLabel=spatialLabel(picked,scene.id);
  const reason=picked&&!pickedLabel?'该对象仅供浏览，无法关联设备。':
    picked&&!candidate?'当前设备类型无法关联「'+pickedLabel+'」。':
    occupied?'该模型已关联「'+(occupied.name||'未命名设备')+'」，请先在该设备上解除关联。':
    candidate&&!next?'请先核对设备所属站点。':'';
  const canBind=editable&&!!next&&!occupied&&!(current&&same);
  return <Dialog title={scene.label+'三维模型'} wide className="ae-spatial-dialog" onClose={onClose}
    footer={<><button type="button" onClick={onClose}>{editable?'取消':'关闭预览'}</button>
      {editable&&<button type="button" className="ae-primary" disabled={!canBind}
        onClick={()=>{if(canBind)onApply(next);}}>
        {!binding?'确认关联':!current&&same?'重新确认':'确认更换'}
      </button>}</>}>
    <p><strong>{name}</strong> · {binding&&`${spatialLabel(binding.instanceId,binding.sceneId)} · v${binding.sceneVersion} · `}{status}</p>
    {failure?<p className="ae-amber" role="alert">三维预览不可用。{options.length>0&&'可通过下拉框核对模型。'}</p>:
      <div className="ae-spatial-preview"><SpatialView kind={scene.module} preview selectedId={picked} onPick={setPicked} onFailure={setFailure}/></div>}
    {options.length>0&&<label>{scene.label}模型对象
      <select value={candidate?.id||''} aria-describedby={hint} onChange={event=>setPicked(event.target.value)}>
        <option value="">请选择模型对象</option>
        {options.map(({id,label})=><option key={id} value={id}>{label}{owner(id)?' · 已占用':''}</option>)}
      </select>
    </label>}
    <p id={hint} className={reason?'ae-amber':''} role="status">{reason||(
      !editable?'仅预览模型，当前无法修改关联。':
      current&&same?'当前已关联此对象。':
      next?`将「${device.name||'未命名设备'}」关联到「${candidate.label}」v${next.sceneVersion}，保存草稿并发布后生效。`:
      '在三维模型或下拉框中选择对象，确认后更新当前编辑内容。'
    )}</p>
  </Dialog>;
}
