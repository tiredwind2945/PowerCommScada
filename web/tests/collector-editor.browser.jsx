import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScreenEditor} from '../features/screens/ScreenEditor.jsx';
createRoot(document.getElementById('root')).render(<ScreenEditor context={{projectId:'collector-ui',revisionId:'draft',actorUserId:'fixture',csrfToken:'fixture',editable:true,visible:true,business:new URLSearchParams(location.search).get('business')||undefined}}/>);
