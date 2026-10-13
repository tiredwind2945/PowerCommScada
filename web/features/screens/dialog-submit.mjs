/** Commit focused drafts, then submit the next render's dialog state once. */
export function createDeferredDialogSubmit({getForm, getLatest, schedule, cancel, commitFocusedField = form => {
  const active = form.ownerDocument?.activeElement;
  if (active && form.contains(active)) active.blur?.();
}}) {
  let pending = false, frame = null, disposed = false;
  const invalidDraft = form => {
    const invalid = form.querySelector('input[aria-invalid="true"],select[aria-invalid="true"],textarea[aria-invalid="true"]');
    if (invalid) {invalid.focus();return true;}
    return false;
  };
  return {
    request() {
      const form = getForm();
      if (disposed || pending || !form || getLatest().disabled) return false;
      pending = true;
      // Runtime callers flush the blur's React update before inspecting errors.
      // Invalid input must never leave an old-value save queued for a later frame.
      commitFocusedField(form);
      if (disposed || getForm() !== form || getLatest().disabled || invalidDraft(form)) {
        pending = false;return false;
      }
      frame = schedule(() => {
        frame = null;
        try {
          if (disposed || getForm() !== form || getLatest().disabled) return;
          // A field can receive new input between the key event and this frame.
          commitFocusedField(form);
          const latest = getLatest();
          if (disposed || getForm() !== form || latest.disabled || invalidDraft(form)) return;
          if (form.reportValidity && !form.reportValidity()) return;
          latest.onSubmit?.();
        } finally {pending = false;}
      });
      return true;
    },
    dispose() {
      disposed = true;
      if (frame !== null) cancel?.(frame);
      frame = null;pending = false;
    }
  };
}
