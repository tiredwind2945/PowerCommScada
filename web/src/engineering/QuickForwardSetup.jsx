import React from 'react';
import './quick-forward-setup.css';

export function QuickForwardSetup({children, onForwarding, disabled = false, canOpenForwarding = false}) {
  return <section className="quick-forward" aria-label="采集转发快捷设置">
    <div className="quick-forward-heading">
      <div><span className="quick-forward-step">01 / 采集</span><h2>连接采集装置</h2></div>
      <p>填写装置地址，选择对应点表。</p>
    </div>
    <div className="quick-forward-sources">{children}</div>
    <details className="quick-forward-more">
      <summary>更多说明与操作</summary>
      <p>当前自动生成支持 IEC 104。连接参数留空时，检查步骤将尝试从点表读取。</p>
      <p>生成采集点后，填写巡视主机接收地址并核对站号和点位索引。已有转发配置不会被快捷设置覆盖。</p>
      <p>保存草稿后仍须检查并发布，再核对节点实际运行状态。</p>
      <button type="button" disabled={disabled || !canOpenForwarding} onClick={onForwarding}>进入转发配置</button>
      {!canOpenForwarding && <small>请先保存采集资料并准备工程草稿。</small>}
    </details>
  </section>;
}
