// One product vocabulary for the browser and the server. Keep rule IDs stable.
import data from './../../../contracts/point-recognition/v1/rules.json' with {type:'json'};
export const ruleVersion=data.ruleVersion;
const compile=rules=>Object.freeze(rules.map(rule=>Object.freeze({...rule,pattern:new RegExp(rule.pattern,rule.flags)})));
export const deviceRules=compile(data.deviceRules);
export const signalRules=compile(data.signalRules);
export const normalization=compile(data.normalization);
export const prefixRules=compile(data.prefixRules);
export const structureRules=compile(data.structureRules);
