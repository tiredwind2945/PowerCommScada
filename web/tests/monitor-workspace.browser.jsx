import React, {useState} from 'react';
import {createRoot} from 'react-dom/client';
import {MonitorWorkspace} from '../workspaces/ops/MonitorWorkspace.jsx';
function Fixture(){
  const [projectId,setProjectId]=useState(new URLSearchParams(location.search).get('project')||'');
  window.setFixtureProject=setProjectId;
  return <MonitorWorkspace context={{embeddedShell:true,visible:true,projectId,onProjectChanged:setProjectId}}/>;
}
createRoot(document.getElementById('root')).render(<Fixture/>);
