import React from 'react';
import {FileText, Plus} from '@phosphor-icons/react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import {Tooltip} from '../../shared/ui/Tooltip.jsx';
import './acquisition-channels.css';
import {FileCheckStatus} from '../../features/project/PointFileDialog.jsx';

export function AcquisitionChannelActions({sources, disabled, limit, onAdd, onBatchImport, toolbarActions, applyAction}) {
  return <div className="ps-channel-toolbar-actions">{toolbarActions}<button type="button" className="eg-button" disabled={disabled||sources.length>=limit} onClick={onBatchImport}>批量导入</button><button type="button" className="eg-button primary" disabled={disabled||sources.length>=limit} onClick={onAdd}><Plus size={16} aria-hidden="true"/>添加采集通道</button>{applyAction}</div>;
}

export function AcquisitionChannels({sources,disabled,limit,onAdd,onBatchImport,onEdit,onRemove,onMaintain,maintainDisabled=false,onExport,exportDisabled=false,exportNeedsSave='请先保存并生效',sourceRef,runtimeChannelId,onView,warnings=[],toolbarActions,showToolbar=true,readOnly=false}) {
  return <section className="ps-acquisition-channels" aria-label="采集通道">
    {showToolbar&&<div className="ps-channel-toolbar"><span>{sources.length} 个通道</span><AcquisitionChannelActions {...{sources,disabled,limit,onAdd,onBatchImport,toolbarActions}}/></div>}
    {sources.length ? <div className="ps-channel-table-wrap"><table className="ps-channel-table">
      <thead><tr><th scope="col">通道名称</th><th scope="col">装置地址</th><th scope="col">点表文件</th><th scope="col">配置状态</th>{(onMaintain||!readOnly)&&<th scope="col">操作</th>}</tr></thead>
      <tbody>{sources.map((source,index)=><tr key={source.channelId} ref={sourceRef?node=>sourceRef(source.channelId,node):undefined} tabIndex={runtimeChannelId===source.channelId?-1:undefined} className={runtimeChannelId===source.channelId?'ps-runtime-target':''}>
        <td>{readOnly?<strong>{source.name}</strong>:<button type="button" className="ps-channel-name-link" disabled={disabled} onClick={()=>onEdit(index)} title={source.name}>{source.name||'未命名通道'}</button>}<small>{source.protocolId==='iec104'?'IEC 104':source.protocolId==='iec61850'?'IEC 61850 MMS':source.protocolId}</small></td>
        <td><span className="ps-channel-address">{source.remoteAddress||'—'}</span>{(!readOnly||source.port)&&<small>端口 {source.port||'自动'}{source.protocolId==='iec61850'?' · '+(source.mms?.ied||'待选 IED'):' · 公共地址 '+(source.commonAddress||'自动')}</small>}</td>
        <td>{source.files.length?source.files.map(file=>{
          const view=onView&&file.contentBase64?(tab,opener)=>onView(source,file,tab,opener):null;
          return <div className="pf-list-file" key={file.fileId||file.name}>
            <div className="ps-channel-file-name"><FileText size={17} aria-hidden="true"/><span title={file.name}>{file.name}</span>
              {view&&<button type="button" className="pf-link pf-view" disabled={disabled} onClick={e=>view('preview',e.currentTarget)}>查看</button>}
            </div>
            {view&&<FileCheckStatus compact disabled={disabled} report={warnings.find(item=>item.fileId===file.fileId&&item.sha256===file.sha256)} onView={view}/>}
          </div>;
        }):source.mms?source.mms.points.length+' 个 MMS 测点':readOnly?'—':'未选择点表'}</td>
        <td><span className="ps-channel-status">{readOnly?(source.enabled?'已发布':'已发布 · 停用'):source.remoteAddress&&(source.files.length||source.mms?.points?.length)?'已填写':'待完善'}</span></td>
        {(onMaintain||!readOnly)&&<td><div className="ps-channel-row-actions">{onMaintain&&<button type="button" disabled={disabled||maintainDisabled} title={maintainDisabled?'请先处理未保存的采集配置':undefined} onClick={()=>onMaintain(source.channelId)}>维护点位</button>}{!readOnly&&<><button type="button" disabled={disabled} aria-label={`编辑${source.name}`} onClick={()=>onEdit(index)}>编辑</button><button type="button" disabled={disabled} aria-label={`移除${source.name}`} onClick={()=>onRemove(index)}>移除</button>{onExport&&source.protocolId!=='iec61850'&&<button type="button" disabled={disabled||exportDisabled} aria-label={`导出${source.name}采集点表`} title={exportDisabled?exportNeedsSave:'导出已保存的采集点表'} onClick={()=>onExport(source)}>导出点表</button>}</>}</div></td>}
      </tr>)}</tbody>
    </table></div> : <div className="ps-channel-empty">{readOnly?<strong>没有可查看的已发布采集通道</strong>:<><strong>还没有采集通道</strong><span>选择点表，填写装置 IP 即可添加。</span></>}</div>}
  </section>;
}

export function AcquisitionChannelDialog({source,creating,busy,error,onCancel,onApply,continueToEquipment=false,children}) {
  return <Dialog className={source.files.length?'ps-channel-with-files':''} title={creating?'添加采集通道':'编辑采集通道'} onClose={onCancel} busy={busy} footer={<><button type="button" className="eg-button" disabled={busy} onClick={onCancel}>取消</button><Tooltip content={continueToEquipment?'确定后点击“检查点表并继续”保存采集草稿并进入设备核对。':'确定后还需点击“保存并生效”，才会应用采集配置。'}><button type="button" className="eg-button primary" disabled={busy} onClick={onApply}>{creating?'添加':'确定'}</button></Tooltip></>}>
    <div className="ps-channel-editor" onKeyDown={event=>{
      if(event.nativeEvent.isComposing)return;
      if(event.key==='Enter'&&event.target.tagName==='INPUT'&&event.target.type!=='file'){
        event.preventDefault();
        if(!busy)onApply();
      }
    }}>
      <div className="ps-channel-detail">{children}</div>

      {error&&<p className="eg-inline-alert" role="alert">{error}</p>}
    </div>
  </Dialog>;
}
