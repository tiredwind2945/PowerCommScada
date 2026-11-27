import {createScadaRequester} from '../../shared/http/scada-http.mjs';
import {randomUuid} from '../../shared/crypto/browser-crypto.mjs';
import {readCurrentProject} from './current-project.mjs';
import {createSetupClient} from './setup-client.mjs';
import {createEngineeringSetupCommands} from './engineering-setup-commands.mjs';

export const stationVoltageLevels = Object.freeze(['0.4','6','10','20','35','66','110','220','330','500','750','1000']);
export const emptyStationInfo = () => ({name:'',voltageLevel:'',city:''});
export function stationInfoErrors(value) {
  const errors={};
  for(const [key,label,limit] of [['name','变电站名称',128],['city','所在城市',64]]) {
    if(typeof value?.[key]!=='string'||!value[key].trim())errors[key]=`请填写${label}。`;
    else if(value[key].trim().length>limit||/[\x00-\x1f\x7f]/.test(value[key]))errors[key]=`${label}格式无效。`;
  }
  if(!stationVoltageLevels.includes(value?.voltageLevel))errors.voltageLevel='请选择电压等级。';
  return errors;
}
export function validStationInfo(value) {
  return !!value&&Object.keys(value).sort().join(',')==='city,name,voltageLevel'
    &&!Object.keys(stationInfoErrors(value)).length&&value.name===value.name.trim()&&value.city===value.city.trim();
}
export function withStationInfo(setup,stationInfo) {
  const {generatedTemplateVersion,generated,...input}=structuredClone(setup);
  const oldName=input.stationInfo?.name;
  input.stationInfo=stationInfo;
  for(const source of input.sources)if(!source.stationName||source.stationName===oldName)source.stationName=stationInfo.name;
  if(input.auxiliaryDraft)input.auxiliaryDraft.stationName=stationInfo.name;
  return input;
}

// Completion is proved from persisted engineering input, never a browser flag.
export function createStationInitialization({business,csrfToken,actorUserId,fetchImpl,isCurrent=()=>true,journalOptions}) {
  const request=createScadaRequester(fetchImpl);
  let project,client,commands,info,unresolved=false;
  const current=()=>{if(!isCurrent())throw Object.assign(Error('会话已切换。'),{stale:true});};
  async function load() {
    project=await readCurrentProject({request});current();
    if(!project)throw Error('当前工程尚未建立，请检查服务初始化状态。');
    client=createSetupClient({projectId:project.projectId,csrfToken,actorUserId,fetchImpl,isCurrent,journalOptions});
    commands=createEngineeringSetupCommands({client,isCurrent});
    // A published station already proves initialization. Unrelated pending
    // configuration edits are recovered by their own workspace, not login.
    if(project.activeRevisionId){
      info=await client.read(project.activeRevisionId);current();
      if(info.setup?.scheme!==business||(Object.hasOwn(info.setup,'stationInfo')&&!validStationInfo(info.setup.stationInfo)))throw Error('已发布工程站点信息无法核验。');
      // Existing published revisions predate stationInfo. Their verified input
      // proves this is an established project; login must not initialize or
      // migrate its engineering data.
      unresolved=false;return {stationInfo:info.setup.stationInfo||null,initialized:true};
    }
    if(client.pendingOperation())await commands.recover();
    const page=await request('/api/v1/draft-revisions/list?'+new URLSearchParams({projectId:project.projectId,limit:'2'}));current();
    if(page.schemaVersion!=='1'||page.projectId!==project.projectId||!Array.isArray(page.drafts)
      ||page.drafts.length>1||page.nextBeforeRevisionNumber)throw Error('当前工程草稿无法唯一确定，请核查工程状态。');
    if(page.activeRevisionId!==(project.activeRevisionId||null))throw Error('工程发布状态已变化，请重新读取。');
    project={...project,rowVersion:page.projectRowVersion};
    const draft=page.drafts[0];
    if(draft&&(draft.status!=='draft'||draft.basedOnRevisionId!==(project.activeRevisionId||null)))throw Error('工程草稿基线已变化，请重新读取。');
    const revisionId=draft?.revisionId||project.activeRevisionId;
    info=revisionId?await client.read(revisionId):null;current();
    if(info?.setup&&info.setup.scheme!==business)throw Error('当前工程业务类型不一致。');
    if(info?.setup?.stationInfo&&!validStationInfo(info.setup.stationInfo))throw Error('站点信息无法核验，请检查工程资料。');
    unresolved=false;
    return {stationInfo:info?.setup?.stationInfo||null,initialized:validStationInfo(info?.setup?.stationInfo)};
  }
  async function save(stationInfo) {
    current();if(!validStationInfo(stationInfo)||!project||!commands)throw Error('请核对站点信息后重试。');
    if(unresolved||client.pendingOperation())throw Error('上次保存结果待核验，请先重新读取。');
    unresolved=true;
    const result=info?.setup
      ? await commands.save(info,withStationInfo(info.setup,stationInfo))
      : await commands.initialize({revisionId:info?.revisionId||'draft-'+randomUuid(),expectedProjectRowVersion:info?.projectRowVersion||project.rowVersion,name:stationInfo.name,scheme:business,stationInfo});
    current();info=result.state;
    if(!validStationInfo(info.setup?.stationInfo)||Object.keys(stationInfo).some(k=>info.setup.stationInfo[k]!==stationInfo[k]))throw Error('站点信息保存后读回不一致，请重新核验。');
    unresolved=false;
    return info;
  }
  return {load,save};
}
