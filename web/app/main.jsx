import React from 'react';
import {createRoot} from 'react-dom/client';
import registry from '@powercomm/host-entry';
import AppShell from './AppShell.jsx';
import InstanceSetup from './InstanceSetup.jsx';

const setup = document.querySelector('meta[name="powercomm-profile"][content="instance-setup"]');
createRoot(document.getElementById('root')).render(<React.StrictMode>{setup ? <InstanceSetup registry={registry}/> : <AppShell registry={registry}/>}</React.StrictMode>);
