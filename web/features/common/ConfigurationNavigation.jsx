import React from 'react';
import {canSwitchConfigurationSection, configurationSectionLabels} from './configuration-navigation.mjs';
import './configuration-navigation.css';

export function ConfigurationNavigation({items, current, pending, busy, onSelect}) {
  const canSelect = next => canSwitchConfigurationSection({current, next, pending, busy});
  return <nav className="pc-configuration-navigation" aria-label="工程配置模块">
    {items.map(item => <button key={item.id} type="button" aria-current={current === item.id ? 'page' : undefined}
      aria-controls={`local-configuration-${item.id}`} disabled={item.disabled || !canSelect(item.id)}
      onClick={() => {if (!item.disabled && canSelect(item.id)) onSelect(item.id);}}>{item.label || configurationSectionLabels[item.id]}</button>)}
  </nav>;
}
