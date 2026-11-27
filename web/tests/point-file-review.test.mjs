import test from 'node:test';
import assert from 'node:assert/strict';
import {ruleVersion,recognizePointName,pointStructure} from '../shared/point-recognition/index.mjs';
import {fileReviewSignature,reviewDraft,validateFileReviews,previewReviewAddress} from '../features/project/point-file-review.mjs';
const evidence=[{sheetName:'遥测',headers:[{index:0,name:'RTU地址'}],sampleRows:[{row:2,cells:['0','气室:温度'],plannedIoa:16385}],review:{ruleVersion,rowCount:1006,units:[{signalId:'temperature',missing:267,count:267}]}}];
test('batch review starts without inferred units or address confirmation and retains prior explicit choices',()=>{
 const file={sha256:'original',sheetReviews:[]},draft=reviewDraft(file,evidence);
 assert.equal(draft[0].address,undefined);assert.deepEqual(draft[0].units,[]);
 draft[0].address={mode:'column',column:0,offset:16385};draft[0].units=[{signalId:'temperature',unit:'℃'}];
 assert.equal(validateFileReviews(draft,evidence),'');assert.equal(previewReviewAddress(evidence[0].sampleRows[0],draft[0].address),16385);
 const saved={...file,sheetReviews:draft};assert.notEqual(fileReviewSignature(file),fileReviewSignature(saved));assert.deepEqual(reviewDraft(saved,evidence),draft);
 assert.deepEqual(file.sheetReviews,[]);
});
test('stale rules, foreign roles, fractional/overflow addresses and malformed source samples cannot be confirmed',()=>{
 for(const mutate of [r=>r.ruleVersion='old',r=>r.units=[{signalId:'unrelated',unit:'V'}],r=>r.units=[{signalId:'temperature',unit:' '}],r=>r.address={mode:'column',column:8,offset:0},r=>r.address={mode:'column',column:0,offset:-1},r=>r.address={mode:'column',column:0,offset:0.5},r=>r.address={mode:'sequence',start:16777215}]){
  const draft=reviewDraft({},evidence);mutate(draft[0]);assert.notEqual(validateFileReviews(draft,evidence),'');
 }
 const draft=reviewDraft({},evidence);draft[0].address={mode:'column',column:0,offset:1};const invalid=structuredClone(evidence);invalid[0].sampleRows[0].cells[0]='';assert.notEqual(validateFileReviews(draft,invalid),'');
});
test('Chaoyang whole signal suffixes group without collapsing sensor numbers, phases or host namespaces',()=>{
 const group=name=>pointStructure(recognizePointName({name,sheet:'遥测'})).groupName;
 for(const suffix of ['_SF6','_O2','通讯状态'])assert.equal(group('开关室SF6传感器7'+suffix),'开关室SF6传感器7');
 assert.notEqual(group('开关室SF6传感器7_SF6'),group('开关室SF6传感器8_SF6'));
 for(const suffix of [':全电流',':动作次数','_阻性电流超标','_最后一次落雷时间'])assert.equal(group('朝佛1170间隔B相避雷器'+suffix),'朝佛1170间隔B相避雷器');
 for(const suffix of ['_全电流','_避雷器动作次数','_传感器状态','_阻性电流超标报警'])assert.equal(group('村阳4UB1线路避雷器B相'+suffix),'村阳4UB1线路避雷器B相');
 assert.notEqual(group('朝佛1170间隔B相避雷器:全电流'),group('朝佛1170间隔A相避雷器:全电流'));
 for(const suffix of ['铁芯电流','油气模块温控异常报警','氢气相对产气率告警'])assert.equal(group('1号主变油色谱'+suffix),'1号主变油色谱');
 assert.notEqual(group('S1_IO泵房风机运行状态'),group('S2_IO泵房风机运行状态'));
 assert.equal(recognizePointName({name:'1号气室:密度（P20）'}).signal.id,'p20');
 assert.equal(recognizePointName({name:'1号气室:密度（P20）'}).signal.unitHint,'');
 for(const name of ['1号气室_SF6气体密度(P20压','1号气室_SF6气体密度(P20压力'])assert.equal(recognizePointName({name}).signal.status,'unmatched');
});
