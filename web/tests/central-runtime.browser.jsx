import React from 'react';
import {createRoot} from 'react-dom/client';
import {ScreenRuntime} from '../features/screens/ScreenRuntime.jsx';

createRoot(document.getElementById('root')).render(<ScreenRuntime context={{projectId:'collector-ui',
  business:'central',autoSelectFirst:true,visible:true,embeddedShell:true}}/>);
