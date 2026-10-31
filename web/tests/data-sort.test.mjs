import assert from 'node:assert/strict';
import {sortPointDirectory} from '../features/data/sort.mjs';
const points=[{pointId:'a',name:'田10线',unit:'A'},{pointId:'b',name:'田2线',unit:''},{pointId:'c',name:'田2线',unit:'V'}];
assert.deepEqual(sortPointDirectory(points,{key:'name'}).map(p=>p.pointId),['b','c','a']);
assert.deepEqual(sortPointDirectory(points,{key:'name',direction:'descending'}).map(p=>p.pointId),['a','b','c']);
assert.deepEqual(sortPointDirectory(points,{key:'ordinal',direction:'descending'}).map(p=>p.displayOrdinal),[3,2,1]);
assert.equal(sortPointDirectory(points,{key:'unit',direction:'descending'}).at(-1).pointId,'b');
assert.equal(points[0].displayOrdinal,undefined);
assert.deepEqual(sortPointDirectory(Array.from({length:1252},(_,i)=>({name:`点${1252-i}`})),{key:'name'})[0].displayOrdinal,1252);
