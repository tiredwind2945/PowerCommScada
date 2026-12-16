import React from 'react';
import {Dialog,Icon} from '../../shared/ui/engineering-ui.jsx';

export function PointEditorContainer({drawer,title,onClose,busy,footer,children}) {
  return <Dialog title={title} onClose={onClose} busy={busy} wide={!drawer} drawer={drawer}
    className={drawer?'ps-point-editor':''} footer={footer}>{children}</Dialog>;
}

export function PointMaintenanceToolbar({inputRef,search,onSearchChange,onSearch,searchLabel='按名称或点位 ID 搜索',placeholder='搜索名称或点位 ID',locked,leading,compact=false,children}) {
  return <div className={`eg-toolbar eg-point-toolbar eg-data-toolbar${compact?' pc-control-point-toolbar':''}`}>
    {leading&&<div className="icm-leading">{leading}</div>}
    <label className="eg-search"><Icon name="search"/><input ref={inputRef} type="search" value={search} onChange={e=>onSearchChange(e.target.value)}
      onKeyDown={e=>{if(e.key==='Enter'){e.preventDefault();if(!locked)onSearch();}}}
      aria-label={searchLabel} placeholder={placeholder}/></label>
    <button className="eg-button" type="button" disabled={locked} onClick={onSearch}>搜索</button>
    {children}
  </div>;
}
