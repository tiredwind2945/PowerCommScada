// Each view owns one in-flight directory read. The liveness predicate also
// guards a response that resolves after a page or authorization context changes.
export function pollDirectory(read, timers = globalThis, interval = 10000, shouldRead = () => true) {
  let stopped = false, pending = false;
  async function run(initial = false) {
    if (stopped || pending || !initial && !shouldRead()) return;
    pending = true;
    try {await read(() => !stopped, initial);}
    finally {pending = false;}
  }
  void run(true);
  // A zero interval loads once; the owning view controls subsequent reads.
  const timer = interval > 0 ? timers.setInterval(() => void run(), interval) : null;
  return () => {stopped = true;if (timer !== null) timers.clearInterval(timer);};
}
