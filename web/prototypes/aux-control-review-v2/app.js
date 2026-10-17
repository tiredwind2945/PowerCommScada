import {mountAuxiliaryPrototype} from './runtime.mjs?v=6';
import {SITES,DEVICES,ALARMS} from './demo-data.mjs?v=4';
mountAuxiliaryPrototype(document.body,{demo:{SITES,DEVICES,ALARMS}});
