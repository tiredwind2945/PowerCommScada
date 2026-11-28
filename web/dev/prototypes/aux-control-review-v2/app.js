import {mountAuxiliaryPrototype} from './runtime.mjs?v=6';
import {SITES,DEVICES,ALARMS,denseRoomDemo} from './demo-data.mjs?v=4';
const review=new URLSearchParams(window.location.search).get('review');
const denseRoom=review==='dense-room'||review==='overlapping-alarms';
mountAuxiliaryPrototype(document.body,{demo:denseRoom?denseRoomDemo(review==='overlapping-alarms'):{SITES,DEVICES,ALARMS},denseRoom});
