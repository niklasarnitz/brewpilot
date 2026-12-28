import { fromByteArray, toByteArray } from 'base64-js';
import type { BleManager, Device } from 'react-native-ble-plx';
import { service } from '@/ble/protocol';
import { commandSession, pendingBleReply } from '@/lib/machine-commands';

export const commandCharacteristic = '6e40000f-b5a3-f393-e0a9-e50e24dcca9e';
const interval = 125;
let transaction = 0;

const noop = () => {};

function bleExchange(manager: BleManager, signal: AbortSignal) {
  return async function run<T>(job: (id: string, check: () => void) => Promise<T>) {
    const id = `machine-command-${++transaction}`;
    let ended = false;
    function check() {
      if (ended || signal.aborted) throw new Error('BLE command connection ended');
    }
    check();
    let stop = noop;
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
