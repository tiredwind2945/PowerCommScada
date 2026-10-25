import React from 'react';
import {createRoot} from 'react-dom/client';
import {EngineeringReview} from './App.jsx';
import '../../workspaces/engineering/engineering.css';
createRoot(document.getElementById('engineering-review-root')).render(<EngineeringReview/>);
