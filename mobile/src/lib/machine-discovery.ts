type Machine = Readonly<{ id: string; name?: string }>;

// Machines are keyed by the hardware ID, never by a display name. Remembered ones are listed first.
export function machineDiscovery(remembered: readonly Machine[] = []) {
  const machines = new Map(remembered.map(({ id, name }) => [id, { id, name, expiresAt: -Infinity }]));

  return {
    observe(id: string, name: string, expiresAt: number) {
      machines.set(id, { id, name, expiresAt });
    },

    nearby(now: number): Machine[] {
      return [...machines.values()].filter((item) => item.expiresAt > now).map(({ id, name }) => ({ id, name }));
    },
  };
}
