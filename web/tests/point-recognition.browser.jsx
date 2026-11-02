// In-memory presentation test only: no engineering/session/device API calls.
import React from 'react';
import {createRoot} from 'react-dom/client';
import {flushSync} from 'react-dom';
import {PointRecognitionPanel} from '../features/point-recognition/PointRecognitionPanel.jsx';
const examples=[
 ['红外空调适配器1#运行状态','遥信'],
 ['SF6_110KVGIS室#110KVGIS室风机开关','遥控'],
 ['海湾消防主机##控制室烟感#3','遥信'],
 ['空调与风机状态','遥信'],
 ['无法识别的现场名称','遥信'],
 ['备用1','遥信']
];
const records=Array.from({length:90},(_,i)=>({recordId:'r'+i,name:examples[i%examples.length][0],sheet:examples[i%examples.length][1],row:i+2,fileId:'本地内存回归'}));
const checks=[],check=(name,pass)=>checks.push({name,pass:!!pass}),frame=()=>new Promise(resolve=>requestAnimationFrame(()=>requestAnimationFrame(resolve)));
try{
 flushSync(()=>createRoot(document.querySelector('#surface')).render(<PointRecognitionPanel records={records}/>));
 const root=document.querySelector('.pr-panel'),select=root.querySelector('select');
 check('待核对范围保留歧义、部分及未识别记录',root.textContent.includes('多候选，待核对')&&root.textContent.includes('未识别'));
 check('长列表按25条分页',root.querySelectorAll('tbody tr').length===25);
 const choose=async value=>{select.value=value;select.dispatchEvent(new Event('change',{bubbles:true}));await frame();};
 await choose('all');
 check('空调附件被识别为空调并保留原名',root.textContent.includes('红外空调适配器1#运行状态')&&[...root.querySelectorAll('tbody tr')].some(row=>row.cells[1].textContent==='红外空调适配器1#运行状态'&&row.cells[2].textContent==='空调'));
 check('SF6主机前缀下的风机显示终端类型及依据',root.textContent.includes('前缀：SF6_110kVGIS室#')&&[...root.querySelectorAll('tbody tr')].some(row=>row.cells[1].textContent.includes('风机开关')&&row.cells[2].textContent==='风机'));
 await choose('output');check('遥控资料独立筛选且不出现绑定或执行按钮',root.querySelectorAll('tbody tr').length===15&&[...root.querySelectorAll('tbody tr')].every(row=>row.textContent.includes('遥控／遥调资料'))&&!root.querySelector('tbody button'));
 await choose('reserved');check('备用记录保留原名',root.querySelectorAll('tbody tr').length===15&&[...root.querySelectorAll('tbody tr')].every(row=>row.cells[1].textContent==='备用1'));
 await choose('all');root.querySelectorAll('.pr-pagination button')[1].click();await frame();check('翻页和切换筛选后页码正确',root.querySelector('.pr-pagination').textContent.includes('2 / 4'));
 await choose('review');check('筛选切换重置页码',root.querySelector('.pr-pagination').textContent.includes('1 / 2'));
 document.querySelector('#result').textContent=JSON.stringify({pass:checks.every(check=>check.pass),checks},null,2);
}catch(error){document.querySelector('#result').textContent=JSON.stringify({pass:false,error:String(error),checks},null,2);}
