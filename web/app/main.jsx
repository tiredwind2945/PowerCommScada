import React from 'react';
import {createRoot} from 'react-dom/client';
import registry from '@powercomm/host-entry';
import AppShell from './AppShell.jsx';
import InstanceStatus from './InstanceStatus.jsx';

const status = document.querySelector('meta[name="powercomm-profile"][content="instance-status"]');
createRoot(document.getElementById('root')).render(<React.StrictMode>{status ? <InstanceStatus registry={registry}/> : <AppShell registry={registry}/>}</React.StrictMode>);
