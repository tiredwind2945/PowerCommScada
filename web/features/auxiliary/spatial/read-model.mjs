import {LoadingManager} from 'three';
import {GLTFLoader} from 'three/addons/loaders/GLTFLoader.js';
import {sha256} from '@noble/hashes/sha256';
import {bytesToHex} from '@noble/hashes/utils';

export function disposeModel(model){
  const materials=new Set(),geometries=new Set();
  model.traverse(node=>{
    if(!node.isMesh)return;
    geometries.add(node.geometry);
    for(const material of [node.material].flat())materials.add(material);
  });
  for(const item of [...materials,...geometries])item.dispose();
}

// Bundled GLBs are self-contained. A manifest is never a source of
// download URLs, live equipment IDs, readings or control actions.
export async function readModel(url,manifest,signal){
  const response=await fetch(url,{signal,mode:'same-origin',redirect:'error'});
  if(!response.ok)throw Error('Model unavailable');
  const bytes=await response.arrayBuffer();
  signal.throwIfAborted();
  if(bytesToHex(sha256(new Uint8Array(bytes)))!==manifest.sha256)throw Error('Model version mismatch');
  const manager=new LoadingManager();
  manager.setURLModifier(()=>{throw Error('External resource refused');});
  const loader=new GLTFLoader(manager);
  const {scene}=await loader.parseAsync(bytes,'');
  if(signal.aborted){disposeModel(scene);signal.throwIfAborted();}
  return scene;
}
