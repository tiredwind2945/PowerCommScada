import {mountAuxiliaryPrototype} from './runtime.mjs?v=5';
import {SITES,DEVICES,ALARMS} from './demo-data.mjs?v=3';
mountAuxiliaryPrototype(document.body,{demo:{SITES,DEVICES,ALARMS}});
