// Use the earliest possible boot time: uptime is rounded down to whole seconds,
// and the machine measured it no earlier than the start of the status read.
function bootedAfterTransfer(transferStartedAt: number, requestedAt: number, uptime: number) {
  return requestedAt - (uptime + 1) * 1000 > transferStartedAt;
}

function installFailure(expected: string, running?: string) {
  if (running === expected) return '';
  return running
    ? `Update not confirmed. Expected ${expected}; the machine is running ${running}.`
    : `Could not confirm that ${expected} booted. Check the running firmware version.`;
}

type Attempt = Readonly<{ id: string; version: string; transferStartedAt: number }>;

// A restart outlives both the BLE connection and the automatic selection retries.
export function bleInstall(settle: (failure: string) => void) {
  let pending: Attempt | undefined;
  let timer: ReturnType<typeof setTimeout> | undefined;

  function cancel() {
    clearTimeout(timer);
    pending = undefined;
  }

  function finish(attempt: Attempt, running?: string) {
    if (pending !== attempt) return;
    cancel();
    settle(installFailure(attempt.version, running));
  }

  return {
    get pending() { return pending; },
    wait(attempt: Attempt) {
      cancel();
      pending = attempt;
      timer = setTimeout(() => finish(attempt), 90000);
    },
    cancel,
    exhausted(id: string) {
      if (pending?.id === id) finish(pending);
    },
    verifyBle(attempt: Attempt | undefined, id: string, running: string, requestedAt: number, uptime: number) {
      // The info was read on a new verified BLE connection, after the attempt began.
      // It can confirm a match even if the app's clock paused during restart.
      if (attempt?.id === id && (running === attempt.version ||
        bootedAfterTransfer(attempt.transferStartedAt, requestedAt, uptime))) finish(attempt, running);
    },
    async verifyLan(id: string, requestedAt: number, uptime: number, signal: AbortSignal,
      readVersion: () => Promise<string>) {
      const attempt = pending;
      // LAN can stay up on the old boot, even if the version string is already a match.
      if (attempt?.id !== id || signal.aborted || !bootedAfterTransfer(attempt.transferStartedAt, requestedAt, uptime)) return;
      const running = await readVersion().catch(() => undefined);
      if (!signal.aborted && running !== undefined) finish(attempt, running);
    },
  };
}
