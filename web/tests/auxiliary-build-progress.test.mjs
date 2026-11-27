import test from 'node:test';
import assert from 'node:assert/strict';
import {rememberBuildStep,resumedBuildTab} from '../features/auxiliary/engineering/build-progress.mjs';

const scope={actor:'operator',projectId:'station',revisionId:'draft'};

test('a fresh tab resumes from the verified draft progress',()=>{
  const storage={getItem:()=>null};
  assert.equal(resumedBuildTab(scope,{generated:true,screenCount:4},storage),'location');
  assert.equal(resumedBuildTab(scope,{generated:true,screenCount:0},storage),'config');
  assert.equal(resumedBuildTab(scope,{generated:false,screenCount:4},storage),null);
  assert.equal(resumedBuildTab(scope,null,storage),null);
});

test('the remembered step survives a reload only in the current account and draft',()=>{
  const values=new Map();
  const storage={getItem:key=>values.get(key),setItem:(key,value)=>values.set(key,value)};
  const setup={generated:true,screenCount:0};
  rememberBuildStep(scope,'location',storage);
  assert.equal(resumedBuildTab(scope,setup,storage),'location');
  for(const other of [{...scope,actor:'other'},{...scope,projectId:'other'},{...scope,revisionId:'other'}]){
    assert.equal(resumedBuildTab(other,setup,storage),'config');
  }
  assert.equal(resumedBuildTab(scope,{...setup,generated:false},storage),null);
  rememberBuildStep(scope,'setup',storage);
  assert.equal(resumedBuildTab(scope,{...setup,screenCount:4},storage),null);
});

test('unavailable browser storage falls back to the verified draft',()=>{
  const unavailable=()=>{throw Error('storage unavailable');};
  const storage={getItem:unavailable,setItem:unavailable};
  assert.doesNotThrow(()=>rememberBuildStep(scope,'location',storage));
  assert.equal(resumedBuildTab(scope,{generated:true,screenCount:4},storage),'location');
});
