// Presentation only: filters and subscriptions always retain the original IDs.
export function channelDisplayName(channel, index = 0, count = 1) {
  const name = String(channel.name || '').trim();
  const id = String(channel.channelId || '');
  const generated = /^(?:channel[-_:])?[0-9a-f]{8}-[0-9a-f-]{27}$/i.test(name);
  if (name && name !== id && !generated) return name;
  // Number unnamed channels within the visible group, never expose an ID as a name.
  return count > 1 ? `采集通道 ${index + 1}` : '采集通道';
}
