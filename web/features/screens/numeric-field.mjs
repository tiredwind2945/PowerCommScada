// Keep a numeric property's editable text separate from the validated scene value.
const numericText = /^[+-]?(?:\d+(?:\.\d*)?|\.\d+)(?:[eE][+-]?\d+)?$/;

export const formatNumericValue = value => Number.isFinite(value) ? String(value) : '';

export function parseNumericDraft(text, {min, max, integer = false} = {}) {
  const source = typeof text === 'string' ? text.trim() : '';
  if (!source || !numericText.test(source)) return {ok: false, error: '请输入完整的数字。'};
  const value = Number(source);
  if (!Number.isFinite(value)) return {ok: false, error: '数值超出可用范围。'};
  if (integer && !Number.isInteger(value)) return {ok: false, error: '请输入整数。'};
  if (Number.isFinite(min) && value < min || Number.isFinite(max) && value > max) {
    const error = Number.isFinite(min) && Number.isFinite(max) ? `数值须在 ${min}～${max} 之间。`
      : Number.isFinite(min) ? `数值不得小于 ${min}。` : `数值不得大于 ${max}。`;
    return {ok: false, error};
  }
  return {ok: true, value};
}

/** Validation and scene updates either succeed together or retain the local draft. */
export function submitNumericDraft(text, constraints, onCommit) {
  const parsed = parseNumericDraft(text, constraints);
  if (!parsed.ok) return parsed;
  try {
    if (onCommit?.(parsed.value) === false) return {ok: false, error: '该数值未应用，请检查后重试。'};
    return parsed;
  } catch (error) {
    return {ok: false, error: typeof error?.message === 'string' && error.message
      ? error.message : '该数值未应用，请检查后重试。'};
  }
}
