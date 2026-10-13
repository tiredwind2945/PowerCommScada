const directions = {
  vertical: {x2: '0%', y2: '100%', css: '180deg'},
  horizontal: {x2: '100%', y2: '0%', css: '90deg'},
  diagonal: {x2: '100%', y2: '100%', css: '135deg'},
};
const shapes = new Set(['rectangle', 'roundRectangle', 'polygon', 'ellipse']);

/** Static surface paint never replaces a bound operating state or transparent fill. */
export function surfaceGradient(element) {
  const gradient = element?.fillGradient;
  if (!shapes.has(element?.kind) || element.binding || element.fill === 'none' || !gradient
    || Object.keys(gradient).sort().join(',') !== 'direction,from,to'
    || !Object.hasOwn(directions, gradient.direction)
    || !/^#[0-9a-f]{6}$/i.test(gradient.from) || !/^#[0-9a-f]{6}$/i.test(gradient.to)) return null;
  return {...gradient, ...directions[gradient.direction]};
}

export function surfaceGradientCss(element) {
  const gradient = surfaceGradient(element);
  return gradient ? `linear-gradient(${gradient.css}, ${gradient.from}, ${gradient.to})` : null;
}
