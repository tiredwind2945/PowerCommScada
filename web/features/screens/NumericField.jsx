import React, {useEffect, useId, useRef, useState} from 'react';
import {formatNumericValue, parseNumericDraft, submitNumericDraft} from './numeric-field.mjs';

/** Number inspector with local drafts; intermediate typing never edits the scene. */
export default function NumericField({value, mixed = false, resetKey, min, max, step, integer = false,
  disabled = false, onCommit, placeholder, onBlur, onKeyDown, className = '', ...inputProps}) {
  const initial = mixed ? '' : formatNumericValue(value);
  const [text, setText] = useState(initial), [error, setError] = useState('');
  const draft = useRef(initial), changed = useRef(false), errorId = `${useId()}-error`;
  const restore = () => {
    const next = mixed ? '' : formatNumericValue(value);
    draft.current = next; changed.current = false;
    setText(next); setError('');
  };
  // Temporary read-only states (for example saving) must not erase an invalid
  // draft or its explanation. Only the actual value or selection resets it.
  useEffect(restore, [value, mixed, resetKey]);
  const complete = () => {
    if (disabled || !changed.current) return;
    const constraints = {min, max, integer};
    const parsed = parseNumericDraft(draft.current, constraints);
    // A syntactic edit that still denotes the current value needs no history entry.
    const result = parsed.ok && !mixed && Object.is(parsed.value, value)
      ? parsed : submitNumericDraft(draft.current, constraints, onCommit);
    if (!result.ok) {setError(result.error); return;}
    draft.current = formatNumericValue(result.value); changed.current = false;
    setText(draft.current); setError('');
  };
  const describedBy = [inputProps['aria-describedby'], error ? errorId : ''].filter(Boolean).join(' ') || undefined;
  return <span className="sc-numeric-field">
    <input {...inputProps} className={className} type="text" inputMode={integer ? 'numeric' : 'decimal'}
      value={text} disabled={disabled} placeholder={placeholder ?? (mixed ? '多个值' : '')}
      aria-invalid={error ? true : undefined} aria-describedby={describedBy}
      data-numeric-min={min} data-numeric-max={max} data-numeric-step={step}
      onChange={event => {
        draft.current = event.target.value; changed.current = true;
        setText(draft.current); setError('');
      }}
      onBlur={event => {complete(); onBlur?.(event);}}
      onKeyDown={event => {
        if (event.key === 'Enter') {event.preventDefault(); event.stopPropagation(); complete();}
        if (event.key === 'Escape') {event.preventDefault(); event.stopPropagation(); restore();}
        onKeyDown?.(event);
      }} />
    {error && <small className="sc-field-error" id={errorId} role="alert">{error}</small>}
  </span>;
}
