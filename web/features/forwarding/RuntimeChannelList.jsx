import React from 'react';
export function RuntimeChannelList({rows, selectedTarget, onSelect, onDetails}) {
  return <div className="pc-runtime-list">{rows.map(row => {
    const selected=selectedTarget?.revisionId===row.target.revisionId&&selectedTarget?.nodeId===row.target.nodeId&&selectedTarget?.channelId===row.target.channelId&&selectedTarget?.destinationId===row.target.destinationId;
    return <div className="pc-runtime-list-row" key={row.target.destinationId||row.target.channelId} data-selected={selected}>
      <button type="button" className="pc-runtime-select" aria-pressed={selected} aria-label={`查看${row.target.name}的${row.target.destinationId?'关联采集':'采集'}点位`} onClick={()=>onSelect(row.target)}>
        <span className="pc-runtime-list-name">{row.target.name}</span>
        <span className="pc-runtime-list-address">{row.address}</span>
        {row.status}
        <span className="pc-runtime-list-count"><small>{row.countLabel}</small><strong>{row.count}</strong></span>
        <span className="pc-runtime-time"><span>{row.timeLabel}</span><time title={row.fullTime}>{row.time}</time></span>
      </button>
      <button type="button" className="pc-runtime-list-details" aria-label={`查看${row.target.name}的排障详情`} onClick={()=>onDetails(row.target)}>详情</button>
    </div>;
  })}</div>;
}
