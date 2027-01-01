const version = 2;
const requestHeader = 10;
const replyHeader = 11;
const requestLimit = 172;
const replyLimit = 244;

export const op = {
  settings: 1, health: 2, counters: 3, diagnostics: 4, shotHistory: 5, liveSamples: 6,
  setMode: 7, setTargets: 8, setName: 9, setCleaning: 10, setScale: 11, reset: 12,
  clearDiagnostics: 13, setTea: 15, scaleAssignments: 16,
  scaleActivity: 18, teach: 19, setSecondaryScale: 21, searchScales: 22, machineName: 23, setMachineName: 24,
} as const;

export type MachineRequest = (operation: number, payload: Uint8Array) => Promise<Uint8Array>;

const reads = new Set<number>([op.settings, op.health, op.counters, op.diagnostics,
  op.shotHistory, op.liveSamples, op.scaleAssignments, op.scaleActivity, op.machineName]);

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
  const { token, ...head } = readReply(hello);
  if (hello.length !== replyHeader || head.operation !== 0 || token === 0 || head.id !== 0 || head.result !== 0)
    throw new Error('Invalid machine session');
  let nextId = 1;
  return async (operation, payload) => {
    if (nextId > 0xFFFFFFFF) throw new Error('Machine session expired');
    const id = nextId++;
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

export function pendingBleReply(bytes: Uint8Array, frame: Uint8Array) {
  const reply = readReply(bytes);
  const view = new DataView(frame.buffer, frame.byteOffset, frame.byteLength);
  if (reply.token !== view.getUint32(2, true)) throw new Error('BLE command session changed');
  const id = view.getUint32(6, true);
  if (reply.id < id) return true; // The previous reply can still be readable.
  return reply.result === 6 && reply.id === id && reply.operation === frame[1];
}

type Link = { failed: () => void; request: MachineRequest };

// A router lives for one selection. Reconnecting replaces its link, never its machine ID.
export function createCommandRouter(machineId: string) {
  let link: Link | undefined;
  let closed = false;
  let tail: Promise<unknown> = Promise.resolve();

  return {
    machineId,
    attach(peerId: string, next: Link) {
      if (closed || peerId !== machineId) return () => {};
      link = next;
      return () => { if (link === next) link = undefined; };
    },
    close() {
      closed = true;
      link = undefined;
    },
    request(operation: number, payload: Uint8Array) {
      if (!Number.isInteger(operation) || operation < 1 || operation > 255 || payload.length > requestLimit - requestHeader)
        return Promise.reject(new Error('Invalid machine command'));
      const bytes = new Uint8Array(payload);
      const readOnly = reads.has(operation);
      const run = tail.then(async () => {
        const current = link;
        if (!current) throw new Error('No command connection to the selected machine');
        try {
          const reply = await current.request(operation, bytes);
          if (closed) throw new Error('Machine selection changed');
          return reply;
        } catch (error) {
          if (error instanceof MachineCommandRejected) {
            if (!readOnly && error.result === 5) throw new UncertainMachineWrite(error);
            throw error;
          }
          if (link === current) {
            link = undefined;
            current.failed();
          }
          throw readOnly ? error : new UncertainMachineWrite(error);
        }
      });
      tail = run.catch(() => {});
      return run;
    },
  };
}
