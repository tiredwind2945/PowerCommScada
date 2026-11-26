// Engineering pages share write/readback and original-operation recovery.
// Business input preparation and publication stay with their owning adapters.
export const engineeringSetupFields = state => ({
  revisionId:state.revisionId,
  expectedRevisionRowVersion:state.revisionRowVersion,
  expectedSetupRowVersion:state.setupRowVersion,
});

export function createEngineeringSetupCommands({client,isCurrent=()=>true}) {
  const current=()=>{
    if(!isCurrent())throw Object.assign(Error('工程或会话已切换。'),{stale:true});
  };
  async function readback(receipt) {
    current();
    const state=await client.read(receipt.revisionId);current();
    if(BigInt(state.revisionRowVersion)<BigInt(receipt.revisionRowVersion)
      ||BigInt(state.setupRowVersion)<BigInt(receipt.setupRowVersion))
      throw Error('工程读回版本早于操作回执，请继续核验原操作。');
    return {receipt,state};
  }
  const commands={
    async initialize(fields) {
      current();return readback(await client.initialize(fields));
    },
    async save(state,setup) {
      current();return readback(await client.save({...engineeringSetupFields(state),setup}));
    },
    async generate(fields,plan,stage) {
      current();return readback(await client.generate({...fields,...(stage?{stage}:{}),
        planSha256:plan.planSha256,planToken:plan.planToken,planCreatedAtUtc:plan.planCreatedAtUtc}));
    },
    async prepare(state,{stage}={}) {
      current();
      const fields=engineeringSetupFields(state),plan=await client.plan({...fields,...(stage?{stage}:{})});current();
      if(!plan.ready)return {ready:false,draft:state,plan,generated:false};
      const result=await commands.generate(fields,plan,stage);
      if(!result.state.generationInputCurrent)throw Error('生成结果未能按当前输入核验，请重新读取工程。');
      return {ready:true,draft:result.state,plan,generated:true};
    },
    async recover() {
      current();
      const receipt=await client.recoverOperation({retain:true});current();
      if(!receipt)return null;
      const result=await readback(receipt);current();
      await client.acknowledgeOperation(receipt);current();
      return result;
    },
  };
  return commands;
}
