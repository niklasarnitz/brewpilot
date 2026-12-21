import { fromByteArray, toByteArray } from 'base64-js';
import type { BleManager, Device } from 'react-native-ble-plx';
import { service } from '@/ble/protocol';
import { commandSession, pendingBleReply } from '@/lib/machine-commands';
import { decodeEnrollment } from '@/lib/machine-identity';

export const commandCharacteristic = '6e40000f-b5a3-f393-e0a9-e50e24dcca9e';
export const enrollmentCharacteristic = '6e400010-b5a3-f393-e0a9-e50e24dcca9e';
const interval = 125;
let transaction = 0;

function bleExchange(manager: BleManager, signal: AbortSignal) {
  return async function run<T>(job: (id: string, check: () => void) => Promise<T>) {
    const id = `machine-command-${++transaction}`;
    let ended = false;
    function check() {
      if (ended || signal.aborted) throw new Error('BLE command connection ended');
    }
    check();
    let stop = () => {};
    let timer: ReturnType<typeof setTimeout> | undefined;
    const abort = new Promise<never>((_, reject) => {
      stop = () => {
        ended = true;
        reject(new Error('BLE command connection ended'));
        void manager.cancelTransaction(id).catch(() => {});
      };
      signal.addEventListener('abort', stop, { once: true });
      timer = setTimeout(stop, 5000);
    });
    try {
      return await Promise.race([job(id, check), abort]);
    } finally {
      clearTimeout(timer);
      signal.removeEventListener('abort', stop);
    }
  };
}

const pause = () => new Promise<void>((resolve) => setTimeout(resolve, interval));

export async function openBleCommands(device: Device, manager: BleManager, signal: AbortSignal) {
  const run = bleExchange(manager, signal);
  const read = async (id: string) => {
    const { value } = await device.readCharacteristicForService(service, commandCharacteristic, id);
    return toByteArray(value ?? '');
  };
  const hello = await run((id) => read(id));
  return commandSession(hello, (frame) => run(async (id, check) => {
    await device.writeCharacteristicWithResponseForService(service, commandCharacteristic, fromByteArray(frame), id);
    while (true) {
      check();
      const bytes = await read(id);
      if (!pendingBleReply(bytes, frame)) return bytes;
      await pause();
    }
  }));
}

export function enrollLan(device: Device, manager: BleManager, signal: AbortSignal) {
  return bleExchange(manager, signal)(async (id, check) => {
    while (true) {
      check();
      const { value } = await device.readCharacteristicForService(service, enrollmentCharacteristic, id);
      const credentials = decodeEnrollment(toByteArray(value ?? ''));
      if (credentials) return { pin: fromByteArray(credentials.digest), bearer: credentials.bearer };
      await pause();
    }
  });
}
