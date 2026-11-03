import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {PublishedConfiguration} from '../workspaces/engineering/PublishedConfiguration.jsx';
function Fixture(){
 const [section,setSection]=useState('acquisition');
 return <><button onClick={()=>setSection('equipment')}>设备测试入口</button><PublishedConfiguration context={{epoch:1,project:{projectId:'project-1',activeRevisionId:'published-1'},business:'central',visible:true,section,onSection:setSection}}/></>;
}
createRoot(document.getElementById('root')).render(<Fixture/>);
