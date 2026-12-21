import { decodeShotRecord } from '../ble/protocol.ts';
import type { MachineRequest } from './machine-commands.ts';

const historyOperation = 5;
const liveOperation = 6;
const historySlots = 20;
const summarySize = 38;
const pageHeader = 25;
const sampleSize = 14;
const viewOf = (bytes: Uint8Array) => new DataView(bytes.buffer, bytes.byteOffset, bytes.byteLength);

export async function readShotSummaries(request: MachineRequest, signal: AbortSignal) {
  const records = [];
  let fault = false;
  for (let slot = 0; slot < historySlots;) {
    signal.throwIfAborted();
    const bytes = await request(historyOperation, Uint8Array.of(slot));
    const [next, storageFault] = bytes;
    const count = (bytes.length - 2) / summarySize;
    if (bytes.length < 2 || next <= slot || next > historySlots || storageFault > 1 ||
      !Number.isInteger(count) || count > 6 || count > next - slot) {
      throw new Error('Invalid shot history page');
    }
    fault ||= storageFault === 1;
    const view = viewOf(bytes);
    for (let i = 0; i < count; ++i) {
      const at = 2 + i * summarySize;
      const record = decodeShotRecord(view, at);
      const id = view.getBigUint64(at + 30, true);
      if (!id || !record.seq) throw new Error('Invalid shot summary identity');
      records.push({ ...record, id: id.toString() });
    }
    slot = next;
  }
  return { records, fault };
}

export async function readLiveSamples(request: MachineRequest, group: number, id: bigint, index: bigint) {
  const payload = new Uint8Array(17);
  const cursor = viewOf(payload);
  cursor.setUint8(0, group);
  cursor.setBigUint64(1, id, true);
  cursor.setBigUint64(9, index, true);
  const bytes = await request(liveOperation, payload);
  const count = (bytes.length - pageHeader) / sampleSize;
  if (bytes.length < pageHeader || !Number.isInteger(count) || count > 14 || bytes[8] > 1) {
    throw new Error('Invalid live shot page');
  }
  const view = viewOf(bytes);
  const shotId = view.getBigUint64(0, true);
  const active = bytes[8] === 1;
  const first = view.getBigUint64(9, true);
  const end = view.getBigUint64(17, true);
  const next = first + BigInt(count);
  if ((!shotId && (active || end !== 0n)) || (id && id !== shotId) || first < index ||
    next > end || (first < end && !count)) {
    throw new Error('Invalid live shot cursor');
  }
  const samples = Array.from({ length: count }, (_, i) => {
    const at = pageHeader + i * sampleSize;
    const t = Number(view.getBigUint64(at, true));
    if (!Number.isSafeInteger(t)) throw new Error('Invalid live sample time');
    const weight = view.getInt16(at + 12, true);
    return {
      t, index: (first + BigInt(i)).toString(),
      pulses: view.getUint32(at + 8, true), grams: weight === -32768 ? null : weight / 10,
    };
  });
  return { id: shotId, active, first, next, end, samples };
}
