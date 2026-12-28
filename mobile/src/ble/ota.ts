import { fromByteArray, toByteArray } from 'base64-js';
import type { Device } from 'react-native-ble-plx';

const service = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
export const firmwareControl = '6e400008-b5a3-f393-e0a9-e50e24dcca9e';
export const firmwareData = '6e400009-b5a3-f393-e0a9-e50e24dcca9e';
const maxWindowBytes = 8192;
const maxWindowPackets = 48;
const results = [
  'Update stopped',
  'Machine not ready. Wait for the boiler to fill and all operations to finish.',
  'Invalid update request',
  'Firmware image too large',
  'Update timed out',
  'Machine disconnected',
  'Update aborted',
  'Flash error',
  'Firmware is for another machine or PCB revision',
  'Firmware checksum mismatch',
  'Update failed',
  'Firmware signature rejected. It was not made for BrewPilot.',
];

function status(value: string | null, size: number, sent: number) {
  const bytes = toByteArray(value ?? '');
  const [version, phase, result, reserved] = bytes;
  if (bytes.length !== 12 || version !== 1 || reserved !== 0 || phase > 3)
    throw new Error('Invalid update status');
  if (phase === 0) throw new Error(results[result] ?? 'Update failed');

  const view = new DataView(bytes.buffer, bytes.byteOffset);
  const received = view.getUint32(4, true);
  if (view.getUint32(8, true) !== size || received > sent)
    throw new Error('Unexpected firmware size or offset');
  if (phase === 3) {
    if (result !== 10 || received !== size) throw new Error('Installation not confirmed');
  } else if (result !== 0 || received === size || (phase === 1 && received !== 0)) {
    throw new Error('Invalid update status');
  }
  return { phase, received };
}

const noop = () => {};

// Bound individual native calls too: a stalled write must not prevent cancellation.
async function bounded<T>(operation: Promise<T>, signal?: AbortSignal): Promise<T> {
  let timer: ReturnType<typeof setTimeout> | undefined;
  let cancel = noop;
  const stop = new Promise<never>((_, reject) => {
    cancel = () => reject(new Error('Update cancelled'));
    signal?.addEventListener('abort', cancel);
    if (signal?.aborted) cancel();
    timer = setTimeout(
      () => reject(new Error('Bluetooth update timed out')),
      signal ? 10_000 : 1000,
    );
  });
  try {
    return await Promise.race([operation, stop]);
  } finally {
    clearTimeout(timer);
    signal?.removeEventListener('abort', cancel);
  }
}

export type UpdateProgress =
  | { fraction: number; phase: 'transfer'; seconds?: number }
  | { phase: 'download' | 'installed' | 'waiting' };

export function transferProgress(received: number, size: number, elapsedMs: number) {
  // Use the board's durable offset, so retries cost time without counting twice.
  return {
    phase: 'transfer' as const,
    fraction: received / size,
    seconds:
      elapsedMs < 1500 ? undefined : Math.ceil(((size - received) * elapsedMs) / received / 1000),
  };
}

// [3][u32 size][64-byte ECDSA signature of the image's SHA-256].
export function updateRequest(size: number, signature: Uint8Array) {
  if (!Number.isInteger(size) || size < 1 || size > 0xFFFFFFFF)
    throw new Error('Invalid firmware image');
  if (signature?.length !== 64)
    throw new Error('Firmware signature is missing or invalid. Nothing was installed.');
  const request = new Uint8Array(69);
  request[0] = 3;
  new DataView(request.buffer).setUint32(1, size, true);
  request.set(signature, 5);
  return request;
}

export async function uploadFirmware(
  device: Device,
  image: Uint8Array,
  progress: (update: UpdateProgress) => void,
  signal: AbortSignal,
  signature: Uint8Array,
): Promise<void> {
  const chunk = Math.min(508, device.mtu - 3 - 4);
  if (!Number.isInteger(chunk) || chunk < 16) throw new Error('Invalid Bluetooth MTU');
  const window = Math.min(maxWindowPackets, Math.floor(maxWindowBytes / chunk)) * chunk;
  const enter = updateRequest(image.length, signature);

  function checkCancelled() {
    if (signal.aborted) throw new Error('Update cancelled');
  }
  function command(bytes: Uint8Array) {
    return device.writeCharacteristicWithResponseForService(service, firmwareControl, fromByteArray(bytes));
  }

  async function sendWindow(offset: number) {
    // Keep payloads full until EOF, including when resuming from a partial acknowledgement.
    const end = Math.min(image.length, offset + window);
    while (offset < end) {
      checkCancelled();
      const next = Math.min(offset + chunk, end);
      const packet = new Uint8Array(4 + next - offset);
      new DataView(packet.buffer).setUint32(0, offset, true);
      packet.set(image.subarray(offset, next), 4);
      await bounded(
        device.writeCharacteristicWithoutResponseForService(service, firmwareData, fromByteArray(packet)),
        signal,
      );
      offset = next;
    }
    return end;
  }

  let confirmed = 0;
  let retries = 0;
  let started: number | undefined;
  function trackProgress(received: number, sent: number) {
    const now = performance.now();
    started ??= now;
    if (received < confirmed) throw new Error('Firmware offset moved backwards');
    if (received > confirmed) {
      confirmed = received;
      retries = 0;
      progress(transferProgress(confirmed, image.length, now - started));
    } else if (sent && ++retries > 5) {
      throw new Error('Firmware update stalled');
    }
  }

  checkCancelled();
  try {
    await bounded(command(enter), signal);
    let sent = 0;
    let waits = 0;
    while (true) {
      checkCancelled();
      // Read after each window, including the last: waiting for a missing notification
      // could outlast the one-second restart delay. Only the board's offset is durable.
      const { value } = await bounded(
        device.readCharacteristicForService(service, firmwareControl),
        signal,
      );
      const { phase, received } = status(value, image.length, sent);
      if (phase === 3) {
        progress({ phase: 'installed' });
        return;
      }
      if (phase === 1) {
        if (sent || ++waits > 50) throw new Error('Machine did not enter update mode');
        await new Promise((resolve) => setTimeout(resolve, 100));
        continue;
      }
      trackProgress(received, sent);
      sent = await sendWindow(received);
    }
  } catch (error) {
    try {
      await bounded(command(Uint8Array.of(2)));
    } catch {
      // The connection may already be gone. Preserve the original failure.
    }
    throw error;
  }
}
