import {ScadaApiError as PointApiError, createScadaRequester} from '../../shared/http/scada-http.mjs';
import {validatePoint} from '@powercomm/point-ui/model';
import {maintenancePointKind, maintenancePointKinds, pointAddressGroup} from './point-entry.mjs';
export {PointApiError};
const idPattern = /^[A-Za-z0-9][A-Za-z0-9._:-]{0,63}$/;
const allTypes = ['single_point', 'double_point', 'analog', 'counter', 'enumeration', 'text'];
const validId = value => typeof value === 'string' && idPattern.test(value);
const validVersion = value => typeof value === 'string' && /^[1-9][0-9]*$/.test(value) && value.length <= 20 && BigInt(value) <= 18446744073709551615n;
export function pointView(point) {
  return {id: point.pointId, name: point.name, type: point.type, unit: point.unit,
    rowVersion: point.rowVersion, inputs: point.iec104Inputs, historyPolicy: point.historyPolicy, ...(Object.hasOwn(point,'stateSemantics') ? {stateSemantics:point.stateSemantics} : {})};
}
const pointValid = point => point && validVersion(point.rowVersion) && Array.isArray(point.iec104Inputs) &&
  !validatePoint(pointView(point), {allowEmptyInputs: true, typeOptions: allTypes.map(value => ({value}))});
export function createScadaPointClient({projectId, csrfToken}, fetcher = globalThis.fetch) {
  const request = createScadaRequester(fetcher, {retryBusyReads: true});
  async function readList(revisionId,{afterPointId='',channelId='',text='',numbered=false,pageNumber=1,pageSize=50,expectedRevisionRowVersion,kind=''}={},signal){
    if(kind&&(!numbered||!maintenancePointKinds.some(([key])=>key===kind))||numbered&&afterPointId||!Number.isInteger(pageSize)||pageSize<1||pageSize>100
      ||numbered&&pageNumber!=='last'&&(!Number.isInteger(pageNumber)||pageNumber<1||pageNumber>2147483647)
      ||expectedRevisionRowVersion&&!validVersion(expectedRevisionRowVersion))throw new PointApiError(400,'点表分页参数无效。');
      const query = new URLSearchParams({projectId, revisionId, limit: String(pageSize)});
      if(numbered){query.set('page',String(pageNumber));if(expectedRevisionRowVersion)query.set('expectedRevisionRowVersion',expectedRevisionRowVersion);}else if (afterPointId) query.set('afterPointId', afterPointId);
      if (channelId) query.set('channelId', channelId);
      if(kind)query.set('kind',kind);
      if (text) {
        if (typeof text !== 'string' || !text.trim() || text.length > 128 || /[\x00-\x1f]/.test(text))
          throw new PointApiError(400, '搜索内容须为 1～128 个字符，且不能包含控制字符。');
        query.set('text', text.trim());
      }
      const body = await request(`/api/v1/draft-points/list?${query}`, {signal});
      if (body.schemaVersion !== '1' || body.projectId !== projectId || body.revisionId !== revisionId ||
          !validVersion(body.revisionRowVersion) || !Array.isArray(body.points) || body.points.length > pageSize ||
          !body.points.every(pointValid) || (body.nextAfterPointId !== null && !validId(body.nextAfterPointId)))
        throw new PointApiError(502, '点表与当前工程不匹配，请重新读取核验。');
      if(numbered){
        const count=body.totalCount,pages=Math.max(1,Math.ceil(count/pageSize));
        const target=pageNumber==='last'?pages:Math.min(pageNumber,pages);
        if(!Number.isSafeInteger(count)||count<0||count>2147483647||body.totalPages!==pages
          ||body.pageNumber!==target||body.pageSize!==pageSize
          ||body.points.length!==Math.min(pageSize,Math.max(0,count-(target-1)*pageSize))
          ||(target===1?body.afterPointId!==null:!validId(body.afterPointId))
          ||(target<pages)!==(body.nextAfterPointId!==null)
          ||expectedRevisionRowVersion&&body.revisionRowVersion!==expectedRevisionRowVersion)
          throw new PointApiError(502,'点表分页统计或版本无法核验，请重新读取。');
      }
      const appendOrder=numbered&&!!channelId&&!!kind;
      let previous = numbered?body.afterPointId||'':afterPointId;
      const seen=new Set(previous?[previous]:[]);
      for (const point of body.points) {
        if (kind&&maintenancePointKind(point.type)!==kind || (appendOrder?seen.has(point.pointId):point.pointId<=previous) ||
            (channelId && !point.iec104Inputs.some(input => input.channelId === channelId)))
          throw new PointApiError(502, '点表分页或通道范围异常，请重新读取。');
        previous = point.pointId;seen.add(previous);
      }
      if (body.nextAfterPointId !== null && (!body.points.length || body.nextAfterPointId !== previous))
        throw new PointApiError(502, '点表分页游标异常。');
      return {...body,...(numbered?{afterPointId:body.afterPointId||''}:{}), points: body.points.map(pointView)};
  }
  return {
    async nextAddresses(revisionId, revisionRowVersion, channelId, signal) {
      const occupied=new Map(), maximum=Object.create(null);
      let afterPointId='';
      for(let batch=0;batch<100;batch++){
        const page=await readList(revisionId,{channelId,afterPointId,pageSize:100},signal);
        if(page.revisionRowVersion!==revisionRowVersion)throw new PointApiError(409,'点表版本已变化，请重新读取后新增。');
        for(const point of page.points)for(const input of point.inputs){
          if(input.channelId!==channelId)continue;
          if(!occupied.has(input.ioa))occupied.set(input.ioa,point.name);
          const group=pointAddressGroup(point.type);
          maximum[group]=Math.max(maximum[group]??0,input.ioa);
        }
        if(!page.nextAfterPointId){
          const next=Object.create(null);
          for(const group of ['signal','measurement','counter']){
            let ioa=(maximum[group]??0)+1;
            while(ioa<=0xffffff&&occupied.has(ioa))ioa++;
            next[group]=ioa<=0xffffff?ioa:'';
          }
          return {suggestions:{[channelId]:next},occupied};
        }
        afterPointId=page.nextAfterPointId;
      }
      return null; // No suggestion from a partial catalogue.
    },
    async get(revisionId, pointId, signal) {
      const query=new URLSearchParams({projectId,revisionId,pointId});
      const result=await request(`/api/v1/draft-points?${query}`,{signal});
      if(result.schemaVersion!=='1'||result.projectId!==projectId||result.revisionId!==revisionId||result.pointId!==pointId||!pointValid(result))
        throw new PointApiError(502,'按原逻辑点 ID 读回的定义不匹配，请继续核对。');
      return pointView(result);
    },
    list:(revisionId,options,signal)=>readList(revisionId,options,signal),
    page:(revisionId,options={},signal)=>readList(revisionId,{...options,numbered:true},signal),
    async save(revisionId, revisionRowVersion, point, editing, signal, reference) {
      if(!editing && Object.hasOwn(point,'sourceKind') && (point.sourceKind!=='unbound'||Object.hasOwn(point,'inputProtocol')||point.inputs?.length||!['single_point','analog'].includes(point.type)))
        throw new PointApiError(400,'未绑定点须为单点或模拟量，且不能声明协议或输入绑定。');
      const body = {schemaVersion: '1', projectId, revisionId, pointId: point.id, type: point.type,
        name: point.name, unit: point.unit, iec104Inputs: point.inputs, historyPolicy: point.historyPolicy,
        expectedRevisionRowVersion: revisionRowVersion};
      if(reference){if(editing||!validId(reference.id)||!validVersion(reference.rowVersion))throw new PointApiError(400,'参考点身份或版本无效。');body.referencePointId=reference.id;body.expectedReferenceRowVersion=reference.rowVersion;if(reference.shiftGeneratedAddresses)body.shiftGeneratedAddresses=true;}
      if (Object.hasOwn(point,'stateSemantics')) body.stateSemantics=point.stateSemantics;
      if (editing) body.expectedPointRowVersion = point.rowVersion;
      else if (point.sourceKind === 'unbound') body.sourceKind='unbound';
      else if (point.inputProtocol === 'iec61850') body.inputProtocol = 'iec61850';
      const result = await request('/api/v1/draft-points', {method: editing ? 'PUT' : 'POST', signal,
        headers: {'Content-Type': 'application/json', 'X-CSRF-Token': csrfToken}, body: JSON.stringify(body)});
      if (result.schemaVersion !== '1' || result.projectId !== projectId || result.revisionId !== revisionId ||
          result.pointId !== point.id || result.type !== point.type || !pointValid(result) ||
          Object.hasOwn(body,'stateSemantics') && (!Object.hasOwn(result,'stateSemantics') || (body.stateSemantics === null ? result.stateSemantics !== null : !result.stateSemantics || (body.stateSemantics.schemaVersion===2?['schemaVersion','openValue','closedValue','origin']:['schemaVersion','falseText','trueText','origin','ruleVersion','category']).some(key => (result.stateSemantics[key] ?? (key === 'origin' ? 'manual' : '')) !== (body.stateSemantics[key] ?? (key === 'origin' ? 'manual' : ''))))))
        throw new PointApiError(502, '保存结果不匹配，请重新读取点表核验。');
      return pointView(result);
    },
    async savePaste(revisionId, revisionRowVersion, points, reference, signal) {
      const validPoint = point => validId(point?.id) && ['single_point','double_point','analog','counter'].includes(point.type)
        && Array.isArray(point.inputs) && point.inputs.length === 1;
      if(!validId(revisionId) || !validVersion(revisionRowVersion) || !Array.isArray(points)
        || points.length < 1 || points.length > 100 || !points.every(validPoint)
        || new Set(points.map(point=>point.id)).size !== points.length
        || reference && (!validId(reference.id) || !validVersion(reference.rowVersion) || reference.shiftGeneratedAddresses !== true))
        throw new PointApiError(400,'粘贴点位、草稿版本或参考点参数无效。');
      const expectedIds=points.map(point=>point.id);
      const body={schemaVersion:'1',projectId,revisionId,expectedRevisionRowVersion:revisionRowVersion,
        points:points.map(point=>({pointId:point.id,name:point.name,type:point.type,unit:point.unit,
          iec104Inputs:point.inputs,historyPolicy:point.historyPolicy??null,
          ...(Object.hasOwn(point,'stateSemantics')?{stateSemantics:point.stateSemantics}:{})})),
        ...(reference?{referencePointId:reference.id,expectedReferenceRowVersion:reference.rowVersion,shiftGeneratedAddresses:true}:{})};
      const unknown=()=>Object.assign(new PointApiError(503,'粘贴结果未知，请按原点位 ID 核对，不要重复提交。','DRAFT_POINT_RESULT_UNKNOWN'),{unknown:true,pointIds:expectedIds});
      let result;
      try {
        result=await request('/api/v1/draft-points/paste',{method:'POST',signal,
          headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},body:JSON.stringify(body)});
      } catch(error) {
        if(error.status===0||error.status===502||error.status===504||error.invalidEvidence||error.code==='DRAFT_POINT_RESULT_UNKNOWN')throw unknown();
        throw error;
      }
      if(!result||result.schemaVersion!=='1'||result.projectId!==projectId||result.revisionId!==revisionId
        ||!validVersion(result.revisionRowVersion)||BigInt(result.revisionRowVersion)!==BigInt(revisionRowVersion)+1n
        ||!Array.isArray(result.pointIds)||result.pointIds.length!==expectedIds.length
        ||result.pointIds.some((id,index)=>id!==expectedIds[index]))throw unknown();
      return result;
    },
    async remove(revisionId, revisionRowVersion, point, signal) {
      const result=await request('/api/v1/draft-points',{method:'DELETE',signal,
        headers:{'Content-Type':'application/json','X-CSRF-Token':csrfToken},
        body:JSON.stringify({schemaVersion:'1',projectId,revisionId,pointId:point.id,
          expectedRevisionRowVersion:revisionRowVersion,expectedPointRowVersion:point.rowVersion})});
      if(result.schemaVersion!=='1'||result.projectId!==projectId||result.revisionId!==revisionId||
        result.pointId!==point.id||result.deleted!==true||!validVersion(result.revisionRowVersion)||
        BigInt(result.revisionRowVersion)!==BigInt(revisionRowVersion)+1n)
        throw new PointApiError(502,'删除结果无法核验，请重新读取点位。');
      return result;
    }
  };
}
