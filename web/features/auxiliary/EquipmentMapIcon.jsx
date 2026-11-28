import React from 'react';
import {auxiliaryAsset} from './native-assets.mjs';
import {equipmentMapAssets} from './equipment-map-assets.mjs';

// Static equipment symbols; selection follows the existing card presentation,
// never changes bindings, device roles, feedback or available commands.
const symbols={
  manual:<><rect x="4" y="3" width="16" height="18" rx="2"/><rect x="8" y="7" width="8" height="7" rx="1"/><path d="M9 18h6m-3-9v3m-1-1h2"/></>,
  infrared:<><rect x="3" y="8" width="6" height="9" rx="2"/><path d="M13 9a5 5 0 0 1 0 7m3-10a9 9 0 0 1 0 13m3-16a13 13 0 0 1 0 19"/></>,
  level:<><path d="M4 3v18h13V3M4 13q3-2 6 0t7 0m3-8h2m-2 4h2m-2 4h2m-2 4h2"/></>,
  gas:<><rect x="5" y="3" width="14" height="18" rx="2"/><circle cx="12" cy="10" r="3"/><path d="M8 17h8"/></>,
  pd:<><rect x="2" y="4" width="20" height="16" rx="2"/><path d="M4 12h4l2-5 3 10 2-5h5"/></>,
  oil:<><path d="M7 4h10l3 6v10H4V10ZM7 8h10m-5 3c-1 2-3 3-3 5a3 3 0 0 0 6 0c0-2-2-3-3-5Z"/></>,
  firePanel:<><rect x="3" y="3" width="18" height="18" rx="2"/><path d="M7 7h10v5H7ZM7 16h2m6 0h2m-10 3h2m6 0h2"/></>,
};
export function EquipmentMapIcon({view,compact=false}){
  const asset=compact?null:equipmentMapAssets[view.visualId];
  if(asset)return <img className="equipment-map-artwork" data-device-symbol={view.visualId} data-asset-source="powercommassets" src={auxiliaryAsset(asset)} alt="" draggable={false}/>;
  const symbol=symbols[view.visualId];
  return symbol?<svg className="equipment-map-symbol" data-device-symbol={view.visualId} viewBox="0 0 24 24" fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" strokeLinejoin="round" aria-hidden="true" focusable="false">{symbol}</svg>:<img className="icon" data-device-symbol={view.visualId||'generic'} src={auxiliaryAsset(view.icon+'.svg')} alt=""/>;
}
