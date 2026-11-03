import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {EngineeringInspection} from '../workspaces/engineering/EngineeringInspection.jsx';
function Fixture(){const [version,setVersion]=useState('1');return <><button onClick={()=>setVersion('2')}>模拟资料换版</button><EngineeringInspection context={{project:{projectId:'project-1'},actorUserId:'fixture',csrfToken:'fixture'}} loaded={{revisionId:'draft-1',setupRowVersion:version,revisionRowVersion:version,setup:{sources:[{files:[{fileId:'f-1'},{fileId:'f-2'},{fileId:'f-3'}]}]}}} dirty={false} disabled={false}/></>;}
createRoot(document.getElementById('root')).render(<Fixture/>);
