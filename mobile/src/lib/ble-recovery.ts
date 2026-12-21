type EndAttempt = (retryAfter?: number) => void;

// One BLE attempt owns its callbacks. A retry never restarts the LAN connection or machine selection.
export function bleRecovery(attach: (signal: AbortSignal, end: EndAttempt) => void) {
  let attempt: AbortController | undefined;
  let pending: ReturnType<typeof setTimeout> | undefined;
  let stopped = false;

  function start() {
    if (stopped || attempt || pending !== undefined) return;
    const current = new AbortController();
    attempt = current;
    attach(current.signal, (retryAfter) => {
      if (attempt !== current) return;
      attempt = undefined;
      current.abort();
      if (retryAfter !== undefined && !stopped) {
        pending = setTimeout(() => {
          pending = undefined;
          start();
        }, retryAfter);
      }
    });
  }

  return { start, stop() {
    stopped = true;
    clearTimeout(pending);
    const current = attempt;
    attempt = undefined;
    current?.abort();
  } };
}
