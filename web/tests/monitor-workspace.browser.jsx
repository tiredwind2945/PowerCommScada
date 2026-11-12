import React, {useState} from 'react';
import {createRoot} from 'react-dom/client';
import {MonitorWorkspace} from '../workspaces/ops/MonitorWorkspace.jsx';
function Fixture(){
  const [projectId,setProjectId]=useState(new URLSearchParams(location.search).get('project')||'');
  window.setFixtureProject=setProjectId;
  const business=new URLSearchParams(location.search).get('business')||undefined;
  return <MonitorWorkspace context={{business,embeddedShell:true,visible:true,projectId,onProjectChanged:setProjectId,onOpenScreenConfiguration:()=>{window.screenConfigOpened=true;}}}/>;
}
createRoot(document.getElementById('root')).render(<Fixture/>);
