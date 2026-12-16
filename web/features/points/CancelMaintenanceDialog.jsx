import React from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';

export function CancelMaintenanceDialog({busy,onClose,onConfirm,exitsEdit=false,keepsDraft=false}){
  return <Dialog title="取消修改？" busy={busy} onClose={onClose} footer={<>
    <button type="button" className="eg-button primary" disabled={busy} onClick={onClose}>继续编辑</button>
    <button type="button" className="eg-button" disabled={busy} onClick={onConfirm}>确认取消</button>
  </>}>
    <p>未保存的修改会被清除。{exitsEdit?'页面将回到已发布的只读视图。':''}已生效的配置不会改变。</p>
    {keepsDraft&&<p>已经保存到工程草稿的内容会保留，不会自动生效。</p>}
  </Dialog>;
}
