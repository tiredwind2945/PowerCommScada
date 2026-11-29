export function createRequestScope(onForbidden) {
  const requests = new Set();
  const nativeFetch = globalThis.fetch.bind(globalThis);
  return {
    fetch(url, options = {}) {
      const controller = new AbortController();
      requests.add(controller);
      const signal = options.signal ? AbortSignal.any([options.signal, controller.signal]) : controller.signal;
      return nativeFetch(url, {...options, signal}).then(response => {
        if (!controller.signal.aborted && response.status === 403) onForbidden();
        return response;
      }).finally(() => requests.delete(controller));
    },
    abort() {
      for (const controller of requests) controller.abort();
      requests.clear();
    }
  };
}
