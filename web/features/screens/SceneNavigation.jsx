import React from 'react';
import {sceneNavigationItems} from './model.mjs';
import {surfaceGradientCss} from './surface-fill.mjs';

const cssColor = (value, fallback) => value === 'none' ? 'transparent'
  : typeof value === 'string' && /^#[0-9a-f]{6}$/i.test(value) ? value : fallback;

export function SceneNavigation({scene, onNavigate, disabled = false}) {
  const items = sceneNavigationItems(scene);
  if (!items.length) return null;
  const group = scene.elements.filter(element => element.groupId === scene.navigation.groupId);
  const paints = new Map(items.map(item => {
    const rectangle = group.find(element => element.kind === 'rectangle' && element.linkScreenId === item.screenId);
    const label = group.find(element => element.kind === 'text' && element.linkScreenId === item.screenId);
    const current = item.screenId === scene.screenId;
    return [item.screenId, {
      '--sc-navigation-button-background': surfaceGradientCss(rectangle) ?? cssColor(rectangle?.fill, current ? '#e8effc' : '#ffffff'),
      '--sc-navigation-button-border': cssColor(rectangle?.stroke, current ? '#93b4ed' : '#dbe3ed'),
      '--sc-navigation-button-color': cssColor(label?.stroke, current ? '#1d4ed8' : '#334155'),
    }];
  }));
  const currentPaint = paints.get(scene.screenId);
  const ordinaryPaint = paints.get(items.find(item => item.screenId !== scene.screenId)?.screenId) ?? currentPaint;
  const style = {
    '--sc-navigation-background': cssColor(scene.background, '#ffffff'),
    '--sc-navigation-border': ordinaryPaint?.['--sc-navigation-button-border'] ?? '#dbe3ed',
    '--sc-navigation-focus': currentPaint?.['--sc-navigation-button-border'] === 'transparent'
      ? '#2563eb' : currentPaint?.['--sc-navigation-button-border'] ?? '#2563eb',
  };
  return <nav className="sc-scene-navigation" aria-label="画面导航" style={style}>{items.map(item =>
    <button type="button" key={item.screenId} aria-current={item.screenId === scene.screenId ? 'page' : undefined}
      style={paints.get(item.screenId)}
      disabled={disabled} onClick={() => {if (!disabled && item.screenId !== scene.screenId) onNavigate?.(item.screenId);}}>
      {item.label}
    </button>)}</nav>;
}
