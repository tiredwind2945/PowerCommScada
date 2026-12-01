import React, {useEffect, useId, useRef, useState} from 'react';
import {ArrowClockwise, ArrowRight, CheckCircle, DownloadSimple, FileZip, FolderSimple, ListChecks, MagnifyingGlass, Power, SlidersHorizontal, Trash, UploadSimple} from '@phosphor-icons/react';

export const backupTitle = '备份与还原';

const tabs = [
  ['export', '导出配置', DownloadSimple],
  ['restore', '还原配置', UploadSimple],
  ['rebuild', '工程重建', ArrowClockwise],
];

function BackupDiagram({kind, localForward, auxiliary}) {
  const steps = {
    export: [[SlidersHorizontal, localForward ? '当前生效配置' : '当前已发布配置'], [FileZip, '导出 ZIP'], [FolderSimple, '保存到本机']],
    restore: [[FileZip, '选择备份 ZIP'], [MagnifyingGlass, auxiliary ? '核对内容与目标节点' : '预览并核对配置'], [CheckCircle, localForward || auxiliary ? '确认后应用配置' : '导入空白工程']],
    rebuild: [[Power, '停止工程运行'], [Trash, '清除工程配置'], [ListChecks, localForward ? '回到采集配置起点' : '重新进入建站向导']],
  }[kind];
  return <figure className="ps-backup-diagram">
    <figcaption>流程示意</figcaption>
    <ol>{steps.map(([StepIcon, label], index) => <li key={label}>
      {index > 0 && <ArrowRight className="ps-backup-diagram-arrow" aria-hidden="true"/>}
      <StepIcon className="ps-backup-diagram-symbol" aria-hidden="true"/>
      <span>{label}</span>
    </li>)}</ol>
  </figure>;
}

export function BackupTabs({panels, notice, lockedTab, localForward = false, auxiliary = false}) {
  const [tab, setTab] = useState('export');
  const id = useId();
  const buttons = useRef([]);
  const available = tabs.filter(([key]) => panels[key]);
  const activeTab = lockedTab || tab;
  useEffect(() => { if (lockedTab) setTab(lockedTab); }, [lockedTab]);

  function handleTabKey(event, index) {
    if (lockedTab) return;
    const last = available.length - 1;
    let next;
    if (event.key === 'ArrowLeft') next = index === 0 ? last : index - 1;
    else if (event.key === 'ArrowRight') next = index === last ? 0 : index + 1;
    else if (event.key === 'Home') next = 0;
    else if (event.key === 'End') next = last;
    else return;
    event.preventDefault();
    setTab(available[next][0]);
    buttons.current[next]?.focus();
  }

  return <>
    <header className="pc-module-header">
      <div className="pc-tabs" role="tablist" aria-label="备份与还原操作">
        {available.map(([key, label, TabIcon], index) => <button key={key} type="button" className="pc-tab" role="tab"
          ref={button => {buttons.current[index] = button;}} id={`${id}-${key}-tab`} aria-controls={`${id}-${key}-panel`}
          aria-selected={activeTab === key} tabIndex={activeTab === key ? 0 : -1} disabled={!!lockedTab && lockedTab !== key}
          onKeyDown={event => handleTabKey(event, index)} onClick={() => setTab(key)}>
          <TabIcon aria-hidden="true"/>{label}
        </button>)}
      </div>
    </header>
    <div className="pc-module-body pc-module-body--inset ps-backup-dialog ps-backup-page">
      {notice}
      {available.map(([key]) => <div key={key} className="ps-backup-tab-panel" role="tabpanel" id={`${id}-${key}-panel`}
        aria-labelledby={`${id}-${key}-tab`} hidden={activeTab !== key} tabIndex={0}>
        {panels[key]}
        <BackupDiagram kind={key} localForward={localForward} auxiliary={auxiliary}/>
      </div>)}
    </div>
  </>;
}
