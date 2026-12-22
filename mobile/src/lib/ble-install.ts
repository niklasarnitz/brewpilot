// Use the earliest possible boot time: uptime is rounded down to whole seconds,
// and the machine measured it no earlier than the start of the status read.
export function bootedAfterTransfer(transferStartedAt: number, requestedAt: number, uptime: number) {
  return requestedAt - (uptime + 1) * 1000 > transferStartedAt;
}

export function installFailure(expected: string, running?: string) {
  if (running === expected) return '';
  return running
    ? `Update not confirmed. Expected ${expected}; the machine is running ${running}.`
    : `Could not confirm that ${expected} booted. Check the running firmware version.`;
}
