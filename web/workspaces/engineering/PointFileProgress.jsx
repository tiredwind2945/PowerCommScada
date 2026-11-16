import React from 'react';
import {Dialog} from '../../shared/ui/engineering-ui.jsx';
import './point-file-progress.css';

export function PointFileProgress({progress}) {
  if (!progress) return null;
  const title = progress.phase === 'reading' ? '正在读取点表' : '正在检查点表';
  return <Dialog title={title} busy showClose={false} onClose={()=>{}}>
    <div className="ps-point-file-progress" role="group" aria-label={title} aria-busy="true" tabIndex={0} onKeyDown={event=>{if(event.key==='Tab')event.preventDefault();}}>
      <p className="ps-point-file-name">{progress.name}</p>
      <div className="ps-point-file-bar" role="progressbar" aria-label="点表加载进度"><span/></div>
      <p role="status" aria-live="polite">{progress.total > 1 ? `第 ${progress.index} / ${progress.total} 份。` : ''}大点表可能需要几秒，请稍候。</p>
    </div>
  </Dialog>;
}
