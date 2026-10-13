import {elementBounds} from './geometry.mjs';
import {sceneNavigationItems} from './model.mjs';

/** Omit a vacant footer reservation only when its navigation is rendered outside the canvas. */
export function sceneCanvasHeight(scene, hideNavigation = false) {
  if (!hideNavigation || !sceneNavigationItems(scene).length) return scene.height;
  const groupId = scene.navigation.groupId;
  const navigationTop = Math.min(...scene.elements.filter(e => e.groupId === groupId).map(e => elementBounds(e).top));
  if (navigationTop < 100 || navigationTop >= scene.height) return scene.height;
  const visible = scene.elements.filter(e => e.groupId !== groupId);
  const content = visible.filter(e => !(e.kind === 'rectangle'
    && e.x === 0 && e.y === 0 && e.width === scene.width && e.height === scene.height && !e.rotation
    && (!e.strokeWidth || e.stroke === 'none') && !e.text && !e.linkScreenId
    && !e.binding && !e.statusBindings && !e.bindingSlot)).map(e => {
      const bottom = elementBounds(e).bottom + (e.binding && !['text', 'value'].includes(e.kind) ? 36 : 0);
      const stroke = e.stroke !== 'none' && !['text', 'value'].includes(e.kind) ? (e.strokeWidth || 0) / 2 : 0;
      return {bottom, paintBottom: bottom + stroke};
    });
  const contentBottom = Math.max(0, ...content.map(e => e.bottom));
  const paintBottom = Math.max(0, ...content.map(e => e.paintBottom));
  // Older/custom layouts may place real content below the navigation. Keep all of it.
  return contentBottom <= navigationTop ? Math.min(scene.height, Math.ceil(Math.max(navigationTop, paintBottom) + 4)) : scene.height;
}
