import React from 'react';
import {createRoot} from 'react-dom/client';
import {ProjectSetup} from '../workspaces/engineering/ProjectSetup.jsx';
createRoot(document.getElementById('root')).render(<ProjectSetup context={{business:'central',visible:true,epoch:1,actorUserId:'fixture',csrfToken:'fixture',revisionId:'draft-1',project:{projectId:'project-1',name:'两站集控资料测试',status:'pending_activation',rowVersion:'1'},onPendingChange:()=>{}}}/>);
