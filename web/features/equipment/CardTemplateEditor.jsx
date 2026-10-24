import React,{useEffect,useState} from 'react';
import {cardTemplateDefinition,compatibleTemplateSlot,templateDeviceErrors} from '../auxiliary/device-cards/template-model.mjs';
import {templateChoices,defaultTemplateMappings,previewTemplateMigration,applyTemplateMigration} from '../auxiliary/device-cards/template-migration.mjs';

export function CardTemplateEditor({device,editable,scopeKey,onChange}){
  const [choice,setChoice]=useState(''),[mappings,setMappings]=useState({}),[preview,setPreview]=useState(null),[confirmed,setConfirmed]=useState(false),[message,setMessage]=useState('');
  const [releasing,setReleasing]=useState(null);
  const options=templateChoices(device),target=options.find(t=>`${t.id}:${t.version}`===choice),pin=device.cardTemplate;
  const definition=pin&&cardTemplateDefinition(pin.templateId,pin.version);
  const validPreview=preview&&preview.source===JSON.stringify(device)&&preview.scopeKey===scopeKey;
  const validRelease=releasing&&releasing.source===JSON.stringify(device)&&releasing.scopeKey===scopeKey;
  useEffect(()=>{setPreview(null);setConfirmed(false);setReleasing(null);},[scopeKey]);
  useEffect(()=>{if(!editable){setPreview(null);setConfirmed(false);setReleasing(null);}},[editable]);
  function select(value){const next=options.find(t=>`${t.id}:${t.version}`===value);setChoice(value);setMappings(next?defaultTemplateMappings(device,next):{});setPreview(null);setConfirmed(false);setReleasing(null);setMessage('');}
  function patch(roleId,change){setMappings(previous=>({...previous,[roleId]:{...previous[roleId],...change}}));setPreview(null);setConfirmed(false);}
  function prepare(){try{setPreview(previewTemplateMigration(device,target.id,target.version,mappings,scopeKey));setConfirmed(false);setMessage('请核对下方固定迁移清单。');}catch(error){setPreview(null);setMessage(error.message);}}
  function apply(){try{if(!editable||!confirmed||!validPreview)return;onChange(applyTemplateMigration(preview,device,scopeKey));select('');setMessage('模板迁移已应用到本地草稿。保存后另行授权发布。');}catch(error){setMessage(error.message);}}
  function release(){if(!editable||!validRelease)return;const next={...device,category:definition.module,configurationStatus:'pending'};delete next.cardTemplate;onChange(next);select('');setMessage('已保留为通用手工设备，槽、原始点绑定和属性均保留。请保存并发布。');}
  if(device.auxiliaryMonitoring)return null;
  return <section className="pc-equipment-card pc-template-editor" aria-label="设备模板版本与升级"><h4>设备模板版本与升级</h4>
    <p>{pin?`${definition?.name||pin.templateId} · 已锁定 v${pin.version}`:'尚未记录模板版本；旧 v1 继续按固定角色文字显示。'}</p>
    <p>模板角色用于监视；设备控制许可需另行配置。</p>
    {pin&&<><p>当前角色按稳定槽 ID 关联，改名保留语义。升级保留已有角色映射和极性。</p><ul>{pin.roles.map(r=><li key={r.roleId}>{definition?.roles.find(role=>role.id===r.roleId)?.name||r.roleId} · <code>{r.slotId}</code>{typeof r.activeValue==='boolean'&&` · 有效原值 ${r.activeValue}`}</li>)}</ul></>}
    {templateDeviceErrors(device).length>0&&<p role="alert">{templateDeviceErrors(device)[0]} 请修正原槽或解除模板后重新采用。</p>}
    <label>目标模板版本<select aria-label="目标模板版本" disabled={!editable} value={target?choice:''} onChange={e=>select(e.target.value)}><option value="">{options.length?'选择版本并核对角色':'当前已是最新内置版本'}</option>{options.map(t=><option key={`${t.id}:${t.version}`} value={`${t.id}:${t.version}`}>{t.name} · v{t.version}{pin?.version===t.version?'（补配角色）':''}</option>)}</select></label>
    {target&&<><div className="pc-monitoring-roles">{target.roles.map(role=>{
      const choice=mappings[role.id]||{},previous=pin?.roles.find(r=>r.roleId===role.id),locked=!!previous;
      return <fieldset key={role.id} disabled={!editable}><legend>{role.name} · {role.required?'必选':'选配'}</legend>
        <label>迁移角色槽<select aria-label={`${role.name}迁移槽`} disabled={locked} value={choice.slotId||'__omit'} onChange={e=>patch(role.id,{slotId:e.target.value})}>
          {!role.required&&<option value="__omit">暂不配置此角色</option>}<option value="__new">新增未绑定槽</option>
          {device.slots.filter(s=>compatibleTemplateSlot(role,s)||s.slotId===previous?.slotId).map(s=><option key={s.slotId} value={s.slotId}>{s.name} · {s.slotId}</option>)}
        </select></label>
        {role.type==='singlePoint'&&choice.slotId!=='__omit'&&<label>{role.on}对应原始值<select aria-label={`${role.name}迁移极性`} disabled={locked} value={choice.activeValue||''} onChange={e=>patch(role.id,{activeValue:e.target.value})}><option value="">必须明确确认</option><option value="true">true（1）</option><option value="false">false（0）</option></select></label>}
        <small>{role.type==='analog'?`模拟量 · ${role.units.join(' / ')}`:`单点状态 · ${role.on} / ${role.off}`}{locked?' · 保留原映射与极性':''}</small>
      </fieldset>;
    })}</div><button type="button" disabled={!editable} onClick={prepare}>生成模板迁移预览</button></>}
    {preview&&!validPreview&&<p role="status">设备或授权上下文已变化，原迁移预览已失效，请重新生成。</p>}
    {validPreview&&<section aria-label="模板迁移固定清单" className="pc-card-checks"><h4>{preview.target.name} → v{preview.target.version}</h4>
      <p>设备、逻辑点、原槽与绑定保持；新增槽尚未绑定。属性值、告警与历史策略原样保留，新角色需另行配置并检查告警覆盖。保存草稿后再发布。</p>
      <table><thead><tr><th>角色</th><th>调整</th><th>稳定槽 / 逻辑点</th><th>单位 / 有效原值</th></tr></thead><tbody>{preview.changes.map(r=><tr key={r.id}><td>{r.name}（{r.required?'必选':'选配'}）</td><td>{r.action}</td><td>{r.slotId||'—'}<br/>{r.pointId||'未绑定'}</td><td>{r.unit||'无单位'}{typeof r.activeValue==='boolean'&&` / ${r.activeValue}`}</td></tr>)}</tbody></table>
      <label className="pc-equipment-check"><input type="checkbox" checked={confirmed} disabled={!editable} onChange={e=>setConfirmed(e.target.checked)}/>已核对角色、极性、必选槽及策略保持项</label>
      <button type="button" disabled={!editable||!confirmed} onClick={apply}>应用模板迁移到本地草稿</button><button type="button" onClick={()=>{setPreview(null);setConfirmed(false);}}>取消迁移预览</button>
    </section>}
    {pin&&<><button type="button" disabled={!editable} onClick={()=>{setPreview(null);setReleasing({scopeKey,source:JSON.stringify(device)});}}>预览解除模板</button>{validRelease&&<div aria-label="解除模板预览"><p>保留为{definition.module}通用设备；全部槽、绑定和属性保留。角色语义及专属动效在发布后解除，告警/历史策略保持原值，请另行核对。</p><button type="button" disabled={!editable} onClick={release}>确认保留为手工设备</button><button type="button" onClick={()=>setReleasing(null)}>取消解除</button></div>}</>}
    {message&&<p role="status">{message}</p>}
  </section>;
}
