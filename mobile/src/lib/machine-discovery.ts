type Transport = 'lan' | 'ble';

type RememberedMachine = Readonly<{ id: string; name?: string }>;

type Selection = Readonly<{
  machines: readonly RememberedMachine[];
  lastSelectedId?: string;
}>;

type Endpoint = Readonly<{
  transport: Transport;
  address: string;
  expiresAt: number;
}>;

type Sighting = RememberedMachine & Endpoint & Readonly<{ observedAt: number }>;

type Machine = {
  id: string;
  name?: string;
  namedAt?: number;
  endpoints: Partial<Record<Transport, Sighting>>;
};

export function machineDiscovery(saved: Selection = { machines: [] }) {
  const machines = new Map<string, Machine>();
  const claims = { lan: new Map<string, Sighting>(), ble: new Map<string, Sighting>() };
  let lastSelectedId = saved.lastSelectedId;

  function getMachine(id: string) {
    let machine = machines.get(id);
    if (!machine) {
      machine = { id, endpoints: {} };
      machines.set(id, machine);
    }
    return machine;
  }

  for (const { id, name } of saved.machines) getMachine(id).name = name;
  if (lastSelectedId) getMachine(lastSelectedId);

  function describe(machine: Machine, now: number) {
    const endpoints: Endpoint[] = [];
    // Prefer LAN without hiding the BLE fallback.
    for (const sighting of [machine.endpoints.lan, machine.endpoints.ble]) {
      if (!sighting || sighting.expiresAt <= now) continue;
      const { transport, address, expiresAt } = sighting;
      if (claims[transport].get(address) === sighting) endpoints.push({ transport, address, expiresAt });
    }
    return { id: machine.id, name: machine.name, endpoints };
  }

  return {
    // Adapters supply the canonical hardware ID, never an address or display name as a substitute.
    // Use one clock for both transports; observedAt is when the sighting was made, not applied.
    // Keep expired claims in memory so delayed sightings can't revive a superseded address.
    observe(sighting: Sighting) {
      const { id, name, transport, address, observedAt } = sighting;
      if (!id) return;
      const observation = { ...sighting };
      const owner = claims[transport].get(address);
      if (!owner || owner.observedAt <= observedAt) claims[transport].set(address, observation);
      const machine = getMachine(id);
      const endpoint = machine.endpoints[transport];
      if (!endpoint || endpoint.observedAt <= observedAt) machine.endpoints[transport] = observation;
      if (name && (machine.namedAt === undefined || machine.namedAt <= observedAt)) {
        machine.name = name;
        machine.namedAt = observedAt;
      }
    },

    list(now: number) {
      return Array.from(machines.values(), (machine) => describe(machine, now));
    },

    select(id: string) {
      if (machines.has(id)) lastSelectedId = id;
    },

    reconnect(now: number) {
      const machine = lastSelectedId ? machines.get(lastSelectedId) : undefined;
      if (!machine) return undefined;
      const target = describe(machine, now);
      return target.endpoints.length ? target : undefined;
    },

    remember(): Selection {
      return { machines: Array.from(machines.values(), ({ id, name }) => ({ id, name })), lastSelectedId };
    },
  };
}
