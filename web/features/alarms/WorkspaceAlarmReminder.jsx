import React,{useEffect,useMemo,useRef,useState} from 'react';
import {createPortal} from 'react-dom';
import {Bell,BellSlash,SpeakerHigh,SpeakerSlash} from '@phosphor-icons/react';
import {HelpTooltip,IconButton} from '../../shared/ui/Tooltip.jsx';
import {createAlarmClient} from './client.mjs';
import {createWorkspaceReminder} from './workspace-reminder.mjs';
import {validId} from './model.mjs';
import './alarms.css';
const labels={off:'未开启',loading:'正在核对当前告警',paused:'浏览器页面隐藏，提醒暂停',unavailable:'读取失败，当前数量未知；正在重试',denied:'授权已失效，提醒已停止'};
export function WorkspaceAlarmReminder({context}){
 const callbacks=useRef(context);callbacks.current=context;
 const [view,setView]=useState({enabled:false,count:null,status:'off'});
 const [sound,setSound]=useState(false),[soundMessage,setSoundMessage]=useState('');
 const audio=useRef(null),lifetime=useRef(0);
 const client=useMemo(()=>createAlarmClient(context),[context.projectId,context.epoch]);
 const monitor=useMemo(()=>createWorkspaceReminder({read:signal=>client.states(signal),onChange:setView,
  onExpired:()=>callbacks.current.onSessionExpired?.(),
  onSound:()=>{const a=audio.current;if(!callbacks.current.visible||a?.state!=='running')return;
   try{const oscillator=a.createOscillator(),gain=a.createGain();oscillator.connect(gain);gain.connect(a.destination);gain.gain.value=0.06;oscillator.frequency.value=660;oscillator.start();oscillator.stop(a.currentTime+0.12);oscillator.onended=()=>{oscillator.disconnect();gain.disconnect();};}catch{/* Text reminder remains available. */}
  }}),[client]);
 useEffect(()=>{
  const visibility=()=>monitor.suspend(document.visibilityState==='hidden');visibility();document.addEventListener('visibilitychange',visibility);
  return()=>{lifetime.current++;monitor.dispose();document.removeEventListener('visibilitychange',visibility);void audio.current?.close().catch(()=>{});audio.current=null;};
 },[monitor]);
 useEffect(()=>{if(!context.visible){lifetime.current++;monitor.stop();void audio.current?.close().catch(()=>{});audio.current=null;setSound(false);setSoundMessage('');}},[context.visible,monitor]);
 useEffect(()=>{if(!view.enabled){lifetime.current++;void audio.current?.close().catch(()=>{});audio.current=null;setSound(false);}},[view.enabled]);
 async function toggleSound(){
  const token=++lifetime.current;
  if(audio.current){void audio.current.close().catch(()=>{});audio.current=null;setSound(false);return;}
  let created;
  try{const Audio=globalThis.AudioContext||globalThis.webkitAudioContext;if(!Audio)throw new Error();created=new Audio();await created.resume();
   if(token!==lifetime.current||!callbacks.current.visible||!monitor.snapshot().enabled){void created.close().catch(()=>{});return;}
   audio.current=created;setSound(true);setSoundMessage('');
  }catch{void created?.close().catch(()=>{});if(token===lifetime.current)setSoundMessage('声音不可用，文字提醒仍有效。');}
 }
 if(!context.visible||!validId(context.projectId))return null;
 const settings=<aside className="pc-alarm-workspace-reminder" aria-label="工作区告警提醒"><strong>告警提醒</strong>
  <span role="status">{view.status==='current'?`当前可见未确认活动告警：${view.count} 条`:labels[view.status]}</span>
  <IconButton label={view.enabled?'停止工作区提醒':'开启工作区提醒'} icon={view.enabled?<BellSlash size={18}/>:<Bell size={18}/>} aria-pressed={view.enabled} onClick={()=>{if(view.enabled){lifetime.current++;monitor.stop();void audio.current?.close().catch(()=>{});audio.current=null;setSound(false);}else monitor.start();}}/>
  <IconButton label={sound?'关闭提醒声音':'开启提醒声音'} icon={sound?<SpeakerHigh size={18}/>:<SpeakerSlash size={18}/>} help={!view.enabled?'请先开启工作区提醒':sound?'关闭提醒声音':'开启提醒声音'} aria-pressed={sound} disabled={!view.enabled} onClick={()=>void toggleSound()}/>
  <HelpTooltip label="告警提醒说明" content="开启后在本工程运行页面间持续提醒；搁置、陈旧和不确定状态不响铃。声音需单独开启。"/>
  {soundMessage&&<span role="status">{soundMessage}</span>}
 </aside>;
 const status=view.status==='current'?(view.count>0?String(view.count):''):({loading:'核对中',paused:'提醒暂停',unavailable:'读取失败',denied:'授权失效'})[view.status];
 const statusDetail=view.status==='current'?`当前可见未确认活动告警：${view.count} 条`:(labels[view.status]||'');
 return <>{context.settingsTarget&&createPortal(settings,context.settingsTarget)}{context.badgeTarget&&status&&createPortal(<span className="pc-alarm-navigation-status" title={statusDetail} aria-label={statusDetail}>{status}</span>,context.badgeTarget)}</>;
}
