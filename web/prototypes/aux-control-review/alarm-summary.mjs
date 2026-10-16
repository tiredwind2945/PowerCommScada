const hasOccurrence = alarm => !alarm.record || !!alarm.record.state.occurrenceId;
export const isPendingAlarm = alarm => hasOccurrence(alarm) && !alarm.ack;
export function summarizeAuxiliaryAlarms(alarms) {
  const active = alarms.filter(alarm => alarm.state === 'active');
  const recovered = alarms.filter(alarm => alarm.state === 'recovered' && hasOccurrence(alarm));
  const pending = alarms.filter(isPendingAlarm).sort((a, b) =>
    Number(b.state === 'active') - Number(a.state === 'active') ||
    ({danger: 0, warning: 1, neutral: 2}[a.severity] ?? 2) - ({danger: 0, warning: 1, neutral: 2}[b.severity] ?? 2));
  const recoveredPending = recovered.filter(isPendingAlarm);
  return {active, recovered, pending, recoveredPending,
    message: `发生中 ${active.length} 条 · 已恢复未确认 ${recoveredPending.length} 条 · 待确认共 ${pending.length} 条`};
}
