import {resolveSummaryPoints} from './model.mjs';
import {readAuxiliarySummary} from './summary-client.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {AuxiliaryView} from './AuxiliaryView.jsx';
import {loadAuxiliaryPointScope} from './point-scope.mjs';
import {createAlarmClient} from '../alarms/client.mjs';
export function AuxiliaryRuntime({page,context,projectName,onRefresh,toolbar,foreground=true}){
  const [summary,setSummary]=useState(null),[summaryNotice,setSummaryNotice]=useState(null);
  const [{ids,priorityIds},setVisiblePoints]=useState({ids:[],priorityIds:[]});
  const [points,setPoints]=useState([]),[readings,setReadings]=useState({}),[pointNotice,setPointNotice]=useState(null),[alarms,setAlarms]=useState(null),[alarmNotice,setAlarmNotice]=useState(null);
  const [dataScope,setDataScope]=useState(''),[alarmScope,setAlarmScope]=useState('');
  const [drawerIds,setDrawerIds]=useState([]),[drawerData,setDrawerData]=useState(null);
  const callbacks=useRef(context);callbacks.current=context;
  const active=context.visible&&foreground;
  const idsKey=JSON.stringify(ids),revisionId=page.revisionId,projectId=page.projectId;
  const scope=JSON.stringify([projectId,revisionId,page.rowVersion,page.scopeGraphVersion,idsKey,context.refreshVersion]),alarmKey=JSON.stringify([projectId,revisionId,page.scopeGraphVersion,context.refreshVersion]);
  const summaryMode=ids.length>auxiliaryPointBudget;
  const liveKey=summaryMode?JSON.stringify(priorityIds):idsKey,liveScope=summaryMode?JSON.stringify([scope,liveKey]):scope;
  const drawerIdsKey=JSON.stringify(drawerIds),drawerScope=JSON.stringify([projectId,revisionId,page.rowVersion,page.scopeGraphVersion,drawerIdsKey,context.refreshVersion]);
  const alarmClient=useMemo(()=>createAlarmClient({projectId,csrfToken:context.csrfToken}),[projectId,context.csrfToken]);
  function pointFailure(error,defaultMessage){
    if(error.status===401)callbacks.current.onSessionExpired?.();
    if([403,409].includes(error.status))callbacks.current.onDirectoryInvalid?.(error);
    return {message:error.message||defaultMessage,canRetry:![401,403,409].includes(error.status)};
  }
  useEffect(()=>{
    setSummary(null);setSummaryNotice(null);
    if(!active||!summaryMode)return;
    let stopped=false,controller=null,timer=null,metadata=null;
    const pointIds=JSON.parse(idsKey);
    async function load(){
      if(stopped||document.hidden)return;
      controller=new AbortController();
      const round=controller,deadline=setTimeout(()=>round.abort(),60000);
      try{
        if(!metadata)metadata=await resolveSummaryPoints(projectId,revisionId,pointIds,round.signal);
        const totals=await readAuxiliarySummary({projectId,revisionId,directory:page.directory,points:metadata,pointIds,signal:round.signal});
        if(!stopped&&!document.hidden){setSummary({scope,metadata,totals});setSummaryNotice(null);}
      }catch(error){
        metadata=null;
        if(!stopped&&!document.hidden){setSummary(null);setSummaryNotice(pointFailure(error,'全站数据摘要同步失败。'));}
      }finally{
        clearTimeout(deadline);controller=null;
        if(!stopped&&!document.hidden)timer=setTimeout(()=>void load(),15000);
      }
    }
    void load();
    return()=>{stopped=true;controller?.abort();if(timer!==null)clearTimeout(timer);};
  },[active,projectId,revisionId,scope,idsKey,summaryMode]);
  useEffect(()=>{
    setPoints([]);setReadings({});setPointNotice(null);
    if(!active||liveKey==='[]')return;
    return loadAuxiliaryPointScope({projectId,revisionId,pointIds:JSON.parse(liveKey)},{
      onMetadata:metadata=>{setPoints(metadata);setDataScope(liveScope);},
      onReadings:values=>{setReadings(values);if(Object.values(values).some(value=>value.confirmed))setPointNotice(null);},
      onError:error=>{
        setReadings({});
        if([401,403,409,502].includes(error.status))setPoints([]);
        setPointNotice(pointFailure(error,'测点同步失败，请重新读取。'));
      },
    });
  },[active,projectId,revisionId,liveScope,liveKey]);
  useEffect(()=>{
    setDrawerData(null);
    if(!active||drawerIdsKey==='[]')return;
    const update=next=>setDrawerData(previous=>({...previous,...next,scope:drawerScope}));
    return loadAuxiliaryPointScope({projectId,revisionId,pointIds:JSON.parse(drawerIdsKey)},{
      onMetadata:points=>update({points}),
      onReadings:readings=>update(Object.values(readings).some(value=>value.confirmed)?{readings,message:''}:{readings}),
      onError:error=>{
        const {message}=pointFailure(error,'设备详情点值同步失败。');
        update({readings:{},message,...([401,403,409,502].includes(error.status)?{points:[]}:null)});
      },
    });
  },[active,projectId,revisionId,drawerScope,drawerIdsKey]);
  useEffect(()=>{
    setAlarms(null);setAlarmNotice({message:'正在核验告警权限…'});if(!active)return;
    let stopped=false,inflight=false;const controller=new AbortController();
    async function load(){if(stopped||inflight)return;inflight=true;try{const result=await alarmClient.states(controller.signal);if(stopped)return;if(result.configRevision!==revisionId)throw new Error('告警运行版本已变化，请刷新工程。');setAlarms(result.states);setAlarmScope(alarmKey);setAlarmNotice(null);}
      catch(error){if(!stopped){setAlarms(null);setAlarmNotice({message:error.status===403?'当前无权读取告警。':error.message||'告警读取失败。',canRetry:![401,403].includes(error.status)});if(error.status===401)callbacks.current.onSessionExpired?.();}}finally{inflight=false;}}
    void load();const timer=setInterval(()=>void load(),15000);return()=>{stopped=true;clearInterval(timer);controller.abort();};
  },[alarmClient,active,revisionId,page.scopeGraphVersion,context.refreshVersion]);
  const shownSummary=active&&summary?.scope===scope?summary:null;
  const shownPoints=useMemo(()=>{
    const livePoints=active&&dataScope===liveScope?points:[];
    return shownSummary?[...new Map([...shownSummary.metadata,...livePoints].map(point=>[point.pointId,point])).values()]:livePoints;
  },[active,dataScope,liveScope,points,shownSummary]);
  const notice=summaryNotice||pointNotice||(shownSummary&&!priorityIds.length
    ?{message:'当前范围使用数据可用性摘要；打开设备详情查看实时值和状态。'}:null);
  if(!context.visible)return null;
  return <AuxiliaryView onAppearance={context.onAppearance} embeddedShell={context.embeddedShell} controlContext={{...context,visible:active,projectId,revisionId}} refreshVersion={context.refreshVersion} openReference={context.openReference} toolbar={toolbar} key={projectId} directory={page.directory} revisionId={revisionId} projectName={projectName} detail={active&&drawerData?.scope===drawerScope?drawerData:null} summaryMode={summaryMode} summaries={shownSummary?.totals||{}} points={shownPoints} readings={active&&dataScope===liveScope?readings:{}} alarms={alarmScope===alarmKey?alarms:null} alarmMessage={alarmNotice?.message} canRetryAlarms={alarmNotice?.canRetry} message={notice?.message} canRetryData={notice?.canRetry} onVisiblePoints={(ids,priorityIds=[])=>setVisiblePoints({ids,priorityIds})} onDrawerPoints={setDrawerIds} onRefresh={onRefresh} onOpenPoint={context.onOpenPoint} onOpenAlarms={context.onOpenAlarms} onOpenEngineering={context.onOpenEngineering} onSessionExpired={context.onSessionExpired} userName={context.userName} onOpenOpsView={context.onOpenOpsView} onOpenDiagnostics={context.onOpenDiagnostics} onOpenWorkspaces={context.onOpenWorkspaces} onOpenPassword={context.onOpenPassword} onLogout={context.onLogout}/>;
}
