import React,{useEffect,useState} from 'react';
import {createEquipmentClient} from '../equipment/client.mjs';
import {AuxiliaryView} from './AuxiliaryView.jsx';
export function AuxiliaryPreview({context,projectName,onOpenPlacement}){
  const [page,setPage]=useState(null),[message,setMessage]=useState('正在读取辅控设备草稿…');
  useEffect(()=>{let stopped=false;const controller=new AbortController();setPage(null);setMessage('正在读取辅控设备草稿…');
    void createEquipmentClient(context).draft(controller.signal).then(result=>{if(!stopped)setPage(result);}).catch(error=>{if(!stopped){setMessage(error.message);if(error.status===401)context.onSessionExpired?.();}});
    return()=>{stopped=true;controller.abort();};
  },[context.projectId,context.revisionId,context.refreshVersion]);
  return page&&page.projectId===context.projectId&&page.revisionId===context.revisionId?<AuxiliaryView directory={page.directory} revisionId={page.revisionId} projectName={projectName} preview onSessionExpired={context.onSessionExpired} onOpenEngineering={onOpenPlacement}/>:<p className="aux-preview-loading" role="status">{message}</p>;
}
