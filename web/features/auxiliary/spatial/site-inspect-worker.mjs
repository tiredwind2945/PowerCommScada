import {inspect} from './site-inspect.mjs';

self.onmessage=({data})=>{
  try{
    const sha256=inspect(data);
    self.postMessage({sha256,bytes:data},[data]);
  }catch(error){
    self.postMessage({error:error.message||'模型校验失败。'});
  }
};
