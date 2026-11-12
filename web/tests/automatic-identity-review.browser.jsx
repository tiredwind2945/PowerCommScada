import React,{useState} from 'react';
import {createRoot} from 'react-dom/client';
import {AutomaticIdentityReview} from '../workspaces/engineering/ProjectSetup.jsx';
const review={fileId:'file-1',channelId:'channel-1',resolutionKey:'auto-identity.'+'a'.repeat(64),pointCount:205,
  changes:Array.from({length:205},(_,i)=>({pointId:`p-${i}`,sheetName:'遥信',row:i+2,ioa:i+1,oldName:`旧点${i+1}`,currentName:`旧点${i+1}`,newName:`新点${i+1}`,oldUnit:'',currentUnit:'',newUnit:'',type:'single_point'}))};
function App(){const [result,setResult]=useState('');return <><AutomaticIdentityReview review={review} disabled={false} onConfirm={(key,value)=>setResult(`${key} ${value}`)}/><output aria-label="核对结果">{result}</output></>;}
createRoot(document.getElementById('root')).render(<App/>);
