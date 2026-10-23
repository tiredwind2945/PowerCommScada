export function sameOriginApiPath(path) {
  if (typeof path !== 'string' || !path.startsWith('/api/') || /[\\\u0000-\u0020#]/.test(path)) throw new TypeError('API requests must use a same-origin API path');
  const parsed = new URL(path, 'https://powercomm.invalid');
  if (parsed.origin !== 'https://powercomm.invalid' || parsed.pathname !== path.split('?')[0]) throw new TypeError('API path must not traverse directories');
  return path;
}
