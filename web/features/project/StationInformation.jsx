import React,{useEffect,useMemo,useRef,useState} from 'react';
import {Field,Dialog} from '../../shared/ui/engineering-ui.jsx';
import {createStationInitialization,emptyStationInfo,stationInfoErrors,stationVoltageLevels,withStationInfo} from './station-info.mjs';
import {createEngineeringSetupCommands} from './engineering-setup-commands.mjs';
import {AuxiliaryBuildPath} from '../auxiliary/engineering/AuxiliaryBuildPath.jsx';
import '../../shared/ui/engineering-task.css';
import './station-information.css';

export function StationInformationForm({initialValue,submitLabel='保存站点信息',onSave,onCancel,onPendingChange,onBusyChange}) {
  const [value,setValue]=useState(()=>initialValue||emptyStationInfo()),[errors,setErrors]=useState({}),[busy,setBusy]=useState(false),[message,setMessage]=useState('');
  const form=useRef(null),working=useRef(false),mounted=useRef(true);
  useEffect(()=>{mounted.current=true;return()=>{mounted.current=false;};},[]);
  const dirty=JSON.stringify(value)!==JSON.stringify(initialValue||emptyStationInfo());
  useEffect(()=>{onPendingChange?.(dirty||busy);return()=>onPendingChange?.(false);},[dirty,busy,onPendingChange]);
  useEffect(()=>{if(!busy)return;const warn=e=>{e.preventDefault();e.returnValue='';};window.addEventListener('beforeunload',warn);return()=>window.removeEventListener('beforeunload',warn);},[busy]);
  async function submit(event) {
    event.preventDefault();if(working.current)return;
    const next={name:value.name.trim(),voltageLevel:value.voltageLevel,city:value.city.trim()},invalid=stationInfoErrors(next);setErrors(invalid);setMessage('');
    if(Object.keys(invalid).length){form.current.querySelector(`[name="${Object.keys(invalid)[0]}"]`)?.focus();return;}
    working.current=true;setBusy(true);onBusyChange?.(true);
    try{await onSave(next);}catch(error){if(mounted.current)setMessage(error.message||'保存失败，请重试。');}
    finally{working.current=false;onBusyChange?.(false);if(mounted.current)setBusy(false);}
  }
  const props=key=>({name:key,id:`station-${key}`,value:value[key],required:true,'aria-invalid':!!errors[key],onChange:e=>{setValue({...value,[key]:e.target.value});setErrors(previous=>({...previous,[key]:undefined}));}});
  return <form ref={form} className="pc-station-form" onSubmit={submit} noValidate>
    <fieldset disabled={busy}>
      <Field standard label="变电站名称" error={errors.name}><input {...props('name')} maxLength={128} autoFocus autoComplete="off" placeholder="例如：育仁变电站"/></Field>
      <Field standard label="电压等级" error={errors.voltageLevel}><select {...props('voltageLevel')}><option value="">请选择主电压等级</option>{stationVoltageLevels.map(level=><option key={level} value={level}>{level} kV</option>)}</select></Field>
      <Field standard label="所在城市" error={errors.city}><input {...props('city')} maxLength={64} autoComplete="address-level2" placeholder="例如：杭州市"/></Field>
    </fieldset>
    {message&&<p className="pc-station-error" role="alert">{message}</p>}
    <div className="pc-station-actions">{onCancel&&<button type="button" className="pc-control" disabled={busy} onClick={onCancel}>取消</button>}<button className="pc-control pc-control--primary" type="submit" disabled={busy}>{busy?'正在保存…':submitLabel}</button></div>
  </form>;
}

export function StationInitialization({business,session,fetchImpl,onComplete,onSessionExpired}) {
  const current=useRef(true),callbacks=useRef({onComplete,onSessionExpired});callbacks.current={onComplete,onSessionExpired};
  const [state,setState]=useState({loading:true}),[attempt,setAttempt]=useState(0);
  const service=useMemo(()=>createStationInitialization({business,csrfToken:session.csrfToken,actorUserId:session.user.userId,fetchImpl,isCurrent:()=>current.current}),[business,session.csrfToken,session.user.userId,fetchImpl]);
  useEffect(()=>{current.current=true;return()=>{current.current=false;};},[]);
  useEffect(()=>{
    let cancelled=false;setState(previous=>({...previous,loading:true}));
    service.load().then(result=>{if(cancelled||!current.current)return;if(result.initialized)callbacks.current.onComplete(false);else setState(previous=>({...result,stationInfo:result.stationInfo||previous.stationInfo}));}).catch(error=>{if(cancelled||!current.current)return;if(error.status===401)callbacks.current.onSessionExpired();else setState(previous=>({...previous,loading:false,error:error.message}));});
    return()=>{cancelled=true;};
  },[service,attempt]);
  if(business==='auxiliary'&&state.loading)return <main className="pc-bootstrap-state" role="status"><p>正在读取站点信息…</p></main>;
  return <main className="pc-station-initialization"><section className={`pc-station-card${business==='auxiliary'?' pc-station-card--build':''}`} aria-labelledby="station-initialization-title">
    {business==='auxiliary'?<AuxiliaryBuildPath step={1}/>:<p className="pc-station-step">工程初始化</p>}<h1 id="station-initialization-title">设置变电站信息</h1>
    {state.loading ? <p role="status">正在读取站点信息…</p> : state.error ? <>
      <p role="alert">{state.error}</p><button className="pc-control" onClick={()=>setAttempt(n=>n+1)}>重新读取</button>
    </> : <>
      <p className="pc-station-description">填写本站基本信息，下一步配置采集通道。</p>
      <StationInformationForm initialValue={state.stationInfo} submitLabel="保存并进入采集配置" onSave={async value=>{
        try {await service.save(value);if(current.current)callbacks.current.onComplete(true);}
        catch(error){if(error.status===401)callbacks.current.onSessionExpired();else if(current.current)setState(previous=>({...previous,recovery:true,stationInfo:value}));throw error;}
      }}/>
      {state.recovery&&<button className="pc-control" onClick={()=>setAttempt(n=>n+1)}>重新读取保存结果</button>}
    </>}

  </section></main>;
}

export function StationInformationEditor({state,client,onSaved,onClose,onPendingChange}) {
  const [busy,setBusy]=useState(false);
  const current=useRef(true);useEffect(()=>{current.current=true;return()=>{current.current=false;};},[]);
  return <Dialog title="站点信息" onClose={onClose} busy={busy}><StationInformationForm initialValue={state.setup.stationInfo} onBusyChange={setBusy} onPendingChange={onPendingChange} onCancel={onClose} onSave={async value=>{
    const commands=createEngineeringSetupCommands({client,isCurrent:()=>current.current});
    if(client.pendingOperation()){const recovered=await commands.recover();if(current.current)onSaved(recovered.state);return;}
    const result=await commands.save(state,withStationInfo(state.setup,value));if(current.current)onSaved(result.state);
  }}/></Dialog>;
}
