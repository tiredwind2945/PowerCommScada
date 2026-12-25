// The slot ID is scoped to the owning equipment. Only generated value pairs
// carry the role in their group ID. A card, caption or free text is never a slot.
export function standardMeasurementRole(e) {
  if (!e?.equipmentId || !e.bindingSlot?.key || e.componentRef || e.modelRef || e.panel) return '';
  if (e.primaryRef?.role==='device' && ['breaker','disconnector'].includes(e.kind)
      && e.bindingSlot.property==='state') return 'position';
  if (e.kind!=='value' || e.primaryRef || e.bindingSlot.property!=='value') return '';
  return /^std-(current|power|reactive|voltage)-.+$/.exec(e.groupId)?.[1] || '';
}
