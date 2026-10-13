import React from 'react';
import {canEditElementProperty} from './symbol-capabilities.mjs';

const hexColor = value => typeof value === 'string' && /^#[0-9a-f]{6}$/i.test(value);
export function defaultFillGradient(element) {
  const from = [element.fill, element.stroke].find(hexColor) || '#2563eb';
  const channels = [1, 3, 5].map(index => parseInt(from.slice(index, index + 2), 16));
  const light = channels[0] * .2126 + channels[1] * .7152 + channels[2] * .0722 > 128;
  return {direction: 'vertical', from, to: light ? '#f1f5f9' : '#101d35'};
}

function ColorField({label, value, disabled, onChange}) {
  return <label className="sc-color-field">{label}<div><input aria-label={label} type="color"
    value={value} disabled={disabled} onChange={event => onChange(event.target.value)} /><code>{value}</code></div></label>;
}

/** Single-shape gradient controls use the same atomic property path as solid colours. */
export function FillStyleFields({element, disabled = false, onChange}) {
  if (!canEditElementProperty(element, 'fillGradient')) return null;
  const gradient = element.fillGradient;
  const update = (key, value) => onChange({...gradient, [key]: value});
  return <>
    <label>填充样式<select aria-label="填充样式" value={gradient ? 'gradient' : 'solid'} disabled={disabled}
      onChange={event => onChange(event.target.value === 'gradient' ? defaultFillGradient(element) : undefined)}>
      <option value="solid">纯色</option><option value="gradient">渐变</option>
    </select></label>
    {gradient && <>
      <label>渐变方向<select aria-label="渐变方向" value={gradient.direction} disabled={disabled}
        onChange={event => update('direction', event.target.value)}>
        <option value="vertical">纵向</option><option value="horizontal">横向</option><option value="diagonal">斜向</option>
      </select></label>
      <div className="sc-field-grid">
        <ColorField label="渐变起色" value={gradient.from} disabled={disabled} onChange={value => update('from', value)} />
        <ColorField label="渐变止色" value={gradient.to} disabled={disabled} onChange={value => update('to', value)} />
      </div>
    </>}
  </>;
}
