import React from 'react';
import {ArrowRight, DesktopTower, FileText, HardDrives} from '@phosphor-icons/react';
import './quick-forward-setup.css';

export function QuickForwardSetup({children, onForwarding, disabled = false, canOpenForwarding = false}) {
  return <section className="quick-forward" aria-label="采集转发快捷设置">
    <div className="quick-forward-flow" aria-label="采集装置、点表、接收端装置">
      <div><span><DesktopTower size={22}/></span><p><strong>采集装置</strong><small>获取现场数据</small></p></div><ArrowRight className="quick-forward-arrow" size={20} aria-hidden="true"/>
      <div><span><FileText size={22}/></span><p><strong>点表</strong><small>核对采集点位</small></p></div><ArrowRight className="quick-forward-arrow" size={20} aria-hidden="true"/>
      <div><span><HardDrives size={22}/></span><p><strong>接收端装置</strong><small>配置数据转发</small></p></div>
    </div>
    <div className="quick-forward-sources">{children}</div>
    <details className="quick-forward-more">
      <summary>更多说明与操作</summary>
      <p>当前自动生成支持 IEC 104。连接参数留空时，检查步骤将尝试从点表读取。</p>
      <p>默认接收端口 9300、站号 0，索引按点表顺序从 1 编号。已有转发配置不会被快捷设置覆盖。</p>
      <p>一键操作将生成并发布配置；请确认点表和接收端约定与实际装置一致。</p>
      <button type="button" disabled={disabled || !canOpenForwarding} onClick={onForwarding}>进入转发配置</button>
      {!canOpenForwarding && <small>请先保存采集资料并准备工程草稿。</small>}
    </details>
  </section>;
}
