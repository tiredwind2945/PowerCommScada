// Presentation labels and navigation policy only; hosts retain configuration authority.
export const configurationSectionLabels = Object.freeze({
  acquisition: '采集配置', forwarding: '转发配置', publication: '保存与应用', maintenance: '维护与记录',
});

export function canSwitchConfigurationSection({current, next, pending = false, pendingOwner, busy = false, recoverySection}) {
  if (current === next) return true;
  // A restored operation may belong to a different section. Returning to its
  // sole owner is safe only when the host proves no other section has pending input.
  if (pending) return !!pendingOwner && next === pendingOwner;
  return !busy || next === recoverySection;
}
