// Each view owns one in-flight directory read. The liveness predicate also
// guards a response that resolves after a page or authorization context changes.
export function pollDirectory(read, timers = globalThis, interval = 10000) {
  let stopped = false, pending = false;
  async function run(initial = false) {
    if (stopped || pending) return;
    pending = true;
    try {await read(() => !stopped, initial);}
    finally {pending = false;}
  }
  void run(true);
  const timer = timers.setInterval(() => void run(), interval);
  return () => {stopped = true;timers.clearInterval(timer);};
}
