import React from 'react';
import officialIcons from './assets/icons.json';
// Static, licensed Phosphor source geometry. No scene text or user resource
// becomes an icon node, tag name, markup, or URL.
function nodes(entries) {
  return entries.map((entry, index) => typeof entry === 'object'
    ? React.createElement(entry.tag, {...entry.props, key: index}, ...nodes(entry.children))
    : entry);
}
export function Icon({name, size = 18, className = ''}) {
  return <svg className={`sc-icon ${className}`} width={size} height={size} viewBox="0 0 256 256" fill="currentColor" aria-hidden="true" focusable="false">{nodes(officialIcons[name] || officialIcons.document)}</svg>;
}
