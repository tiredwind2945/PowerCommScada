import {mountAuxiliaryPrototype} from './runtime.mjs';
import {SITES,DEVICES,ALARMS} from './demo-data.mjs';
mountAuxiliaryPrototype(document.body,{demo:{SITES,DEVICES,ALARMS}});
