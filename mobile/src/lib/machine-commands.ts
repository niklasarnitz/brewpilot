const version = 2;
const requestHeader = 10;
const replyHeader = 11;
const requestLimit = 172;
const replyLimit = 244;

export const op = {
  settings: 1, health: 2, counters: 3, diagnostics: 4, shotHistory: 5, liveSamples: 6,
  setMode: 7, setTargets: 8, setName: 9, setCleaning: 10, setScale: 11, reset: 12,
  clearDiagnostics: 13, repairDoses: 14, setTea: 15, scaleAssignments: 16,
  repairCleaning: 17, scaleActivity: 18, teach: 19, calibrate: 20, setSecondaryScale: 21, searchScales: 22,
} as const;

type Transport = 'lan' | 'ble';
export type MachineRequest = (operation: number, payload: Uint8Array, forEdit?: boolean) => Promise<Uint8Array>;

export function commandAvailability(available: readonly Transport[], locked: boolean) {
  return { transport: available.at(0), commandsOnline: available.length > 0 && !locked };
}

const reads = new Set<number>([op.settings, op.health, op.counters, op.diagnostics,
  op.shotHistory, op.liveSamples, op.scaleAssignments, op.scaleActivity]);

export class MachineCommandRejected extends Error {
  readonly result: number;

  constructor(result: number) {
    super(['', 'Machine is busy', 'Machine storage is unavailable', 'Invalid request', 'Stale request',
      'Duplicate request; original result unavailable'][result] ?? 'Machine rejected the request');
    this.name = 'MachineCommandRejected';
    this.result = result;
  }
}

export class UncertainMachineWrite extends Error {
  constructor(cause: unknown) {
    super('The machine may have applied the change. Refresh its state before trying again.', { cause });
    this.name = 'UncertainMachineWrite';
  }
}

function readReply(bytes: Uint8Array) {
  if (bytes.length < replyHeader || bytes.length > replyLimit || bytes[0] !== version || bytes[10] > 6)
    throw new Error('Invalid machine reply');
  const view = new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);
  return { operation: bytes[1], token: view.getUint32(2, true), id: view.getUint32(6, true), result: bytes[10] };
}

export function commandSession(hello: Uint8Array, exchange: (frame: Uint8Array) => Promise<Uint8Array>): MachineRequest {
  const { operation, token, id, result } = readReply(hello);
  if (hello.length !== replyHeader || operation !== 0 || token === 0 || id !== 0 || result !== 0)
    throw new Error('Invalid machine session');
  return commandFrames(token, exchange);
}

function commandFrames(token: number, exchange: (frame: Uint8Array) => Promise<Uint8Array>): MachineRequest {
  let nextId = 1;
  return async (operation, payload) => {
    if (token && nextId > 0xffffffff) throw new Error('Machine session expired');
    const id = token ? nextId++ : 1; // Sessionless reads have no replay state.
    const frame = new Uint8Array(requestHeader + payload.length);
    frame[0] = version;
    frame[1] = operation;
    const view = new DataView(frame.buffer);
    view.setUint32(2, token, true);
    view.setUint32(6, id, true);
    frame.set(payload, requestHeader);

    const bytes = await exchange(frame);
    const reply = readReply(bytes);
    if (reply.token !== token || reply.id !== id || reply.operation !== operation || reply.result === 6)
      throw new Error('No definitive machine reply');
    // Duplicate carries no original result. Surface it without dropping a link that can read back state.
    if (reply.result !== 0) throw new MachineCommandRejected(reply.result);
    return bytes.slice(replyHeader);
  };
}

type LanRoute = 'status' | 'session' | 'command' | 'firmware' | 'firmwareInstall' | 'firmware/check';
type LanExchange = (route: LanRoute, body: Uint8Array) => Promise<Uint8Array>;

export function machineLanRequests() {
  const pending = new Map<string, Promise<void>>();
  const empty = new Uint8Array(0);

  return function connect(id: string, signal: AbortSignal, send: LanExchange) {
    function exchange(route: LanRoute, body: Uint8Array = empty) {
      const run = (pending.get(id) ?? Promise.resolve()).then(async () => {
        if (signal.aborted) throw new Error('LAN connection ended');
        const reply = await send(route, body);
        if (signal.aborted) throw new Error('LAN connection ended');
        return reply;
      });
      // An aborted link can still own the native HTTPS socket until its exchange settles.
      const tail = run.then(() => {}, () => {});
      pending.set(id, tail);
      void tail.then(() => {
        if (pending.get(id) === tail) pending.delete(id);
      });
      return run;
    }

    const post = (frame: Uint8Array) => exchange('command', frame);
    const observe = commandFrames(0, post);
    let session: MachineRequest | undefined;
    const commands: MachineRequest = async (operation, payload, forEdit) => {
      const editingSettings = operation === op.settings && forEdit;
      if (reads.has(operation) && !editingSettings) return observe(operation, payload);
      for (let attempt = 0; ; attempt++) {
        session ??= commandSession(await exchange('session'), post);
        try {
          return await session(operation, payload);
        } catch (error) {
          if (!(error instanceof MachineCommandRejected) || error.result !== 4) throw error;
          session = undefined;
          if (attempt || !editingSettings) throw error;
        }
      }
    };
    return {
      status: () => exchange('status'),
      commands,
      firmware: () => exchange('firmware'),
      installFirmware: (ticket: Uint8Array) => exchange('firmwareInstall', ticket.slice()),
      checkFirmware: () => exchange('firmware/check'),
    };
  };
}

export function pendingBleReply(bytes: Uint8Array, frame: Uint8Array) {
  const reply = readReply(bytes);
  const view = new DataView(frame.buffer, frame.byteOffset, frame.byteLength);
  if (reply.token !== view.getUint32(2, true)) throw new Error('BLE command session changed');
  const id = view.getUint32(6, true);
  if (reply.id < id) return true; // The previous reply can still be readable.
  return reply.result === 6 && reply.id === id && reply.operation === frame[1];
}

type Link = { request: MachineRequest; failed: () => void };

// A router lives for one selection. Replacing a transport never changes its machine ID.
export function machineCommands(machineId: string) {
  const links: Partial<Record<Transport, Link>> = {};
  let closed = false;
  let tail: Promise<unknown> = Promise.resolve();

  function detach(transport: Transport, link: Link) {
    if (links[transport] !== link) return;
    delete links[transport];
    return link;
  }

  return {
    machineId,
    attach(transport: Transport, peerId: string, link: Link) {
      if (closed || peerId !== machineId) return () => {};
      links[transport] = link;
      return () => { detach(transport, link); };
    },
    close() {
      closed = true;
      delete links.lan;
      delete links.ble;
    },
    request(operation: number, payload: Uint8Array, forEdit?: boolean) {
      if (!Number.isInteger(operation) || operation < 1 || operation > 255 || payload.length > requestLimit - requestHeader)
        return Promise.reject(new Error('Invalid machine command'));
      const bytes = payload.slice();
      const readOnly = reads.has(operation);
      const run = tail.then(async () => {
        for (const transport of ['lan', 'ble'] as const) {
          const link = links[transport];
          if (!link || closed) continue;
          try {
            const reply = await link.request(operation, bytes, forEdit);
            if (closed) throw new Error('Machine selection changed');
            return reply;
          } catch (error) {
            if (error instanceof MachineCommandRejected) {
              if (!readOnly && error.result === 5) throw new UncertainMachineWrite(error);
              throw error;
            }
            detach(transport, link)?.failed();
            if (!readOnly) throw new UncertainMachineWrite(error);
          }
        }
        throw new Error('No command connection to the selected machine');
      });
      tail = run.catch(() => {});
      return run;
    },
  };
}
