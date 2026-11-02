import {mountAuxiliarySurface} from '../../../features/auxiliary/native/runtime.mjs';
import {SITES,DEVICES,ALARMS} from './demo-data.mjs';
mountAuxiliarySurface(document.body,{demo:{SITES,DEVICES,ALARMS}});
