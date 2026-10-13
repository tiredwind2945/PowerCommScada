// Manual queries have no polling or retry. A cancelled response cannot restore
// data or expire a replacement session, even if the fetch implementation
// ignores AbortSignal and completes later.
export function createDiagnosticQuery({read, onState, onSessionExpired}) {
  let serial = 0, controller = null, disposed = false;
  function cancel() {serial++;controller?.abort();controller = null;}
  return {
    cancel,
    clear() {cancel();if (!disposed) onState({busy: false, result: null, error: null});},
    dispose() {cancel();disposed = true;},
    async run(scope) {
      if (disposed) return;
      cancel();const requestId = serial;controller = new AbortController();
      onState({busy: true, result: null, error: null});
      try {
        const result = await read(scope, controller.signal);
        if (!disposed && requestId === serial) onState({busy: false, result, error: null});
      } catch (error) {
        if (disposed || requestId !== serial) return;
        onState({busy: false, result: null, error});
        if (error.status === 401) onSessionExpired?.();
      } finally {if (requestId === serial) controller = null;}
    }
  };
}
