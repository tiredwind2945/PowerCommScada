import {resolveSummaryPoints} from './model.mjs';
import {readAuxiliarySummary} from './summary-client.mjs';
import {auxiliaryPointBudget} from './point-budget.mjs';
import React,{useEffect,useMemo,useRef,useState} from 'react';
import {AuxiliaryView} from './AuxiliaryView.jsx';
import {loadAuxiliaryPointScope} from './point-scope.mjs';
import {createAlarmClient} from '../alarms/client.mjs';
export function AuxiliaryRuntime({page,context,projectName,onRefresh,toolbar,foreground=true}){
  const [summaries,setSummaries]=useState({}),[summaryScope,setSummaryScope]=useState('');
  const [ids,setIds]=useState([]),[points,setPoints]=useState([]),[readings,setReadings]=useState({}),[pointNotice,setPointNotice]=useState(null),[alarms,setAlarms]=useState(null),[alarmNotice,setAlarmNotice]=useState(null);
  const [dataScope,setDataScope]=useState(''),[alarmScope,setAlarmScope]=useState('');
  const callbacks=useRef(context);callbacks.current=context;
  const active=context.visible&&foreground;
  const idsKey=JSON.stringify(ids),revisionId=page.revisionId,projectId=page.projectId;
  const scope=JSON.stringify([projectId,revisionId,page.rowVersion,page.scopeGraphVersion,idsKey,context.refreshVersion]),alarmKey=JSON.stringify([projectId,revisionId,page.scopeGraphVersion,context.refreshVersion]);
  const alarmClient=useMemo(()=>createAlarmClient({projectId,csrfToken:context.csrfToken}),[projectId,context.csrfToken]);
  useEffect(()=>{
    setPoints([]);setReadings({});setSummaries({});setPointNotice(null);if(!active)return;
    let stopped=false;
    function fail(error){if(stopped)return;setReadings({});if([401,403,409,502].includes(error.status))setPoints([]);setPointNotice({message:error.message||'测点同步失败，请重新读取。',canRetry:![401,403,409].includes(error.status)});if(error.status===401)callbacks.current.onSessionExpired?.();if([403,409].includes(error.status))callbacks.current.onDirectoryInvalid?.(error);}
    if(ids.length>auxiliaryPointBudget){
      let controller=null,timer=null,inflight=false,metadata=null;
      async function load(){if(stopped||inflight||document.hidden)return;inflight=true;
        controller=new AbortController();const round=controller,deadline=setTimeout(()=>round.abort(),60000);
        try{if(!metadata)metadata=await resolveSummaryPoints(projectId,revisionId,ids,round.signal);
          const summary=await readAuxiliarySummary({projectId,revisionId,directory:page.directory,points:metadata,pointIds:ids,signal:controller.signal});
          if(!stopped&&!document.hidden){setPoints(metadata);setDataScope(scope);setSummaries(summary);setSummaryScope(scope);setPointNotice({message:'当前范围使用数据可用性摘要；打开设备详情查看实时值和状态。'});}
        }catch(error){if(!stopped){metadata=null;setSummaries({});if(!document.hidden)fail(error);}}
        finally{clearTimeout(deadline);controller=null;inflight=false;if(!stopped&&!document.hidden)timer=setTimeout(()=>void load(),15000);}
      }
      const visibility=()=>{if(document.hidden){setSummaries({});controller?.abort();if(timer!==null)clearTimeout(timer);}else {if(timer!==null)clearTimeout(timer);void load();}};
      document.addEventListener('visibilitychange',visibility);void load();
      return()=>{stopped=true;controller?.abort();if(timer!==null)clearTimeout(timer);document.removeEventListener('visibilitychange',visibility);};
    }
    const stop=loadAuxiliaryPointScope({projectId,revisionId,pointIds:JSON.parse(idsKey)},{onMetadata:metadata=>{setPoints(metadata);setDataScope(scope);},onReadings:values=>{if(!stopped){setReadings(values);if(Object.values(values).some(value=>value.confirmed))setPointNotice(null);}},onError:fail});
    return()=>{stopped=true;stop();};
  },[active,projectId,revisionId,page.rowVersion,page.scopeGraphVersion,idsKey,context.refreshVersion]);
  useEffect(()=>{
    setAlarms(null);setAlarmNotice({message:'正在核验告警权限…'});if(!active)return;
    let stopped=false,inflight=false;const controller=new AbortController();
    async function load(){if(stopped||inflight)return;inflight=true;try{const result=await alarmClient.states(controller.signal);if(stopped)return;if(result.configRevision!==revisionId)throw new Error('告警运行版本已变化，请刷新工程。');setAlarms(result.states);setAlarmScope(alarmKey);setAlarmNotice(null);}
      catch(error){if(!stopped){setAlarms(null);setAlarmNotice({message:error.status===403?'当前无权读取告警。':error.message||'告警读取失败。',canRetry:![401,403].includes(error.status)});if(error.status===401)callbacks.current.onSessionExpired?.();}}finally{inflight=false;}}
    void load();const timer=setInterval(()=>void load(),15000);return()=>{stopped=true;clearInterval(timer);controller.abort();};
  },[alarmClient,active,revisionId,page.scopeGraphVersion,context.refreshVersion]);
  if(!context.visible)return null;
  return <AuxiliaryView onAppearance={context.onAppearance} embeddedShell={context.embeddedShell} controlContext={{...context,visible:active,projectId,revisionId}} refreshVersion={context.refreshVersion} openReference={context.openReference} toolbar={toolbar} key={projectId} directory={page.directory} revisionId={revisionId} projectName={projectName} summaries={summaryScope===scope?summaries:{}} points={dataScope===scope?points:[]} readings={dataScope===scope?readings:{}} alarms={alarmScope===alarmKey?alarms:null} alarmMessage={alarmNotice?.message} canRetryAlarms={alarmNotice?.canRetry} message={pointNotice?.message} canRetryData={pointNotice?.canRetry} onVisiblePoints={setIds} onRefresh={onRefresh} onOpenPoint={context.onOpenPoint} onOpenAlarms={context.onOpenAlarms} onOpenEngineering={context.onOpenEngineering} onSessionExpired={context.onSessionExpired} userName={context.userName} onOpenOpsView={context.onOpenOpsView} onOpenDiagnostics={context.onOpenDiagnostics} onOpenWorkspaces={context.onOpenWorkspaces} onOpenPassword={context.onOpenPassword} onLogout={context.onLogout}/>;
}
