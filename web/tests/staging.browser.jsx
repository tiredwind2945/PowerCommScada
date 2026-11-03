import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {EngineeringStaging} from '../workspaces/engineering/EngineeringStaging.jsx';
function Fixture(){const [version,setVersion]=useState('1');return <><button onClick={()=>setVersion('2')}>模拟资料换版</button><EngineeringStaging context={{project:{projectId:'p'},actorUserId:'u',csrfToken:'fixture'}} loaded={{revisionId:'r',setupRowVersion:version,revisionRowVersion:'1'}} inspection={{taskId:'i',state:'completed',validation:{completed:true},errorCount:0,reports:[{complete:true}],setupRowVersion:'1',revisionRowVersion:'1'}}/></>;}
createRoot(document.getElementById('root')).render(<Fixture/>);
