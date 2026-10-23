import React from 'react';
import {createRoot} from 'react-dom/client';
import registry from '@powercomm/host-entry';
import AppShell from './AppShell.jsx';

createRoot(document.getElementById('root')).render(<React.StrictMode><AppShell registry={registry}/></React.StrictMode>);
