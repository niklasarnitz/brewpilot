import { fromByteArray, toByteArray } from 'base64-js';
import type { Device } from 'react-native-ble-plx';

const service = '6e400001-b5a3-f393-e0a9-e50e24dcca9e';
const control = '6e400008-b5a3-f393-e0a9-e50e24dcca9e';
const data = '6e400009-b5a3-f393-e0a9-e50e24dcca9e';
const step = 4096;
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

// Bound individual native calls too: a stalled write must not prevent cancellation.
async function bounded<T>(operation: Promise<T>, signal?: AbortSignal): Promise<T> {
  let timer: ReturnType<typeof setTimeout>;
  let cancel: () => void;
  const stop = new Promise<never>((_, reject) => {
    cancel = () => reject(new Error('Update cancelled'));
    signal?.addEventListener('abort', cancel);
    if (signal?.aborted) cancel();
    timer = setTimeout(
      () => reject(new Error('Bluetooth update timed out')),
      signal ? 10000 : 1000,
    );
  });
  try {
    return await Promise.race([operation, stop]);
  } finally {
    clearTimeout(timer!);
    signal?.removeEventListener('abort', cancel!);
  }
}

export type UpdateProgress =
  | { phase: 'download' | 'waiting' | 'installed' }
  | { phase: 'transfer'; fraction: number; seconds?: number };

export function transferProgress(received: number, size: number, elapsedMs: number) {
  // Use the board's durable offset, so retries cost time without counting twice.
  return {
    phase: 'transfer' as const,
    fraction: received / size,
    seconds:
      elapsedMs < 1500 ? undefined : Math.ceil(((size - received) * elapsedMs) / received / 1000),
  };
}

// Protocol 1 enters update mode with [1][u32 size][md5]; protocol 2 refuses that and wants
// [3][u32 size][64-byte ECDSA signature of the image's SHA-256].
export function updateRequest(
  protocol: number,
  size: number,
  { md5, signature }: { md5?: Uint8Array; signature?: Uint8Array } = {},
) {
  if (!Number.isInteger(size) || size < 1 || size > 0xffffffff)
    throw new Error('Invalid firmware image');
  const signed = protocol >= 2;
  if (signed) {
    if (signature?.length !== 64)
      throw new Error('Firmware signature is missing or invalid. Nothing was installed.');
  } else if (md5?.length !== 16) {
    throw new Error('Invalid firmware image or MD5');
  }
  const request = new Uint8Array(signed ? 69 : 21);
  request[0] = signed ? 3 : 1;
  new DataView(request.buffer).setUint32(1, size, true);
  request.set(signed ? signature! : md5!, 5);
  return request;
}

export async function uploadFirmware(
  device: Device,
  image: Uint8Array,
  progress: (update: UpdateProgress) => void,
  signal: AbortSignal,
  { protocol, md5, signature }: { protocol: number; md5?: Uint8Array; signature?: Uint8Array } = {
    protocol: 1,
  },
): Promise<void> {
  const chunk = Math.min(508, device.mtu - 3 - 4);
  if (!Number.isInteger(chunk) || chunk < 16) throw new Error('Invalid Bluetooth MTU');
  const enter = updateRequest(protocol, image.length, { md5, signature });

  function checkCancelled() {
    if (signal.aborted) throw new Error('Update cancelled');
  }
  function command(bytes: Uint8Array) {
    return device.writeCharacteristicWithResponseForService(service, control, fromByteArray(bytes));
  }

  async function sendWindow(offset: number) {
    const end = Math.min(image.length, (Math.floor(offset / step) + 1) * step);
    while (offset < end) {
      checkCancelled();
      const next = Math.min(offset + chunk, end);
      const packet = new Uint8Array(4 + next - offset);
      new DataView(packet.buffer).setUint32(0, offset, true);
      packet.set(image.subarray(offset, next), 4);
      await bounded(
        device.writeCharacteristicWithoutResponseForService(service, data, fromByteArray(packet)),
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
        device.readCharacteristicForService(service, control),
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
