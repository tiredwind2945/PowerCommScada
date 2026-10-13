import React, {useState} from 'react';
import {groupedPermissions, permissionLabel} from './labels.mjs';
export function PermissionsEditor({permissions, descriptors = [], templates = [], value, onChange, disabled}) {
  const [search, setSearch] = useState(''), [template, setTemplate] = useState('');
  const selected = templates.find(item => item.templateId === template);
  const sensitive = new Set(descriptors.filter(item => item.sensitive).map(item => item.key));
  const groups = groupedPermissions(permissions, search);
  function toggle(field, key, checked) {onChange({...value, [field]: checked ? [...(value[field] || []), key].sort() : (value[field] || []).filter(item => item !== key)});}
  return <div className="pc-iam-permission-editor">
    <div className="pc-iam-fields"><label><span>按模板开始</span><select value={template} disabled={disabled || !templates.length} onChange={event => setTemplate(event.target.value)}><option value="">选择常用角色模板</option>{templates.map(item => <option key={item.templateId} value={item.templateId}>{item.name}</option>)}</select></label><div className="pc-iam-actions"><button type="button" disabled={disabled || !selected} onClick={() => onChange({...value, permissions: selected.permissions.slice(), delegablePermissions: selected.delegablePermissions.slice()})}>使用模板填写</button></div><label><span>查找动作权限</span><input value={search} maxLength="128" disabled={disabled} placeholder="名称、模块或权限码" onChange={event => setSearch(event.target.value)}/></label></div>
    <p className="pc-iam-muted">已选 {value.permissions.length} 项执行动作，{(value.delegablePermissions || []).length} 项可授予动作。模板只填写待保存内容；保存与分配仍由服务端按当前授权核验。</p>
    <p className="pc-iam-note">执行动作与可授予动作分别配置。可授予范围不会自动成为当前用户的执行权限；工作区入口也不会替代业务动作授权。敏感动作及未启用模块仍受服务端能力限制。</p>
    {groups.map(group => <fieldset className="pc-iam-permission-group" key={group.id}><legend>{group.name}</legend>{group.permissions.map(key => <div className="pc-iam-permission-row" key={key}><div><strong>{permissionLabel(key)}</strong>{sensitive.has(key) && <span className="pc-iam-badge">敏感动作</span>}<details><summary>动作标识</summary><code>{key}</code><small>已登记模块：{descriptors.find(item => item.key === key)?.module || group.name}</small></details></div><label className="pc-iam-check"><input type="checkbox" disabled={disabled} checked={value.permissions.includes(key)} onChange={event => toggle('permissions', key, event.target.checked)}/><span>可执行</span></label><label className="pc-iam-check"><input type="checkbox" disabled={disabled} checked={(value.delegablePermissions || []).includes(key)} onChange={event => toggle('delegablePermissions', key, event.target.checked)}/><span>可授予</span></label></div>)}</fieldset>)}
    {!groups.length && <p className="pc-iam-muted">没有匹配的已登记动作。</p>}
  </div>;
}
