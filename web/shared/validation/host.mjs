// Shared endpoint host syntax; ports and paths are validated separately.
const ipv4Valid = value => /^\d{1,3}(?:\.\d{1,3}){3}$/.test(value)
  && value.split('.').every(part => (part.length === 1 || !part.startsWith('0')) && Number(part) <= 255);
function ipv6Valid(value) {
  let address = value;
  if (address.includes('%')) {
    const scoped = address.split('%');
    if (scoped.length !== 2 || !/^[A-Za-z0-9_.-]{1,64}$/.test(scoped[1])) return false;
    [address] = scoped;
  }
  if (address.includes('.')) {
    const separator = address.lastIndexOf(':');
    if (separator < 0 || !ipv4Valid(address.slice(separator + 1))) return false;
    // An embedded IPv4 tail occupies exactly two IPv6 groups.
    address = `${address.slice(0, separator)}:0:0`;
  }
  const compressed = address.split('::');
  if (compressed.length > 2) return false;
  const groups = compressed.flatMap(part => part ? part.split(':') : []);
  if (!groups.every(part => /^[A-Fa-f0-9]{1,4}$/.test(part))) return false;
  return compressed.length === 2 ? groups.length < 8 : groups.length === 8;
}
// Acquisition endpoints require literal addresses rather than DNS host names.
export function ipValid(value) {
  return typeof value === 'string' && value.length <= 128
    && (value.includes(':') ? ipv6Valid(value) : ipv4Valid(value));
}
// Permit incomplete addresses while editing, but reject unsupported input whole.
export function ipInputAllowed(value) {
  return typeof value === 'string' && value.length <= 128
    && /^[A-Fa-f0-9:.]*(?:%[A-Za-z0-9_.-]*)?$/.test(value);
}
export function hostValid(value) {
  if (typeof value !== 'string' || !value || value.length > 254 || /[\s/\\\[\]]/.test(value)) return false;
  // IPv6 literals are unbracketed. A single colon therefore cannot hide host:port.
  if (value.includes(':')) return ipv6Valid(value);
  if (value.includes('.') && /^[\d.]+$/.test(value)) return ipv4Valid(value);
  const hostname = value.endsWith('.') ? value.slice(0, -1) : value;
  return hostname.length > 0 && hostname.length <= 253 && hostname.split('.').every(label =>
    label.length <= 63 && /^[A-Za-z0-9](?:[A-Za-z0-9-]*[A-Za-z0-9])?$/.test(label));
}
