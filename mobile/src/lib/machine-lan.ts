import { fromByteArray, toByteArray } from 'base64-js';
import { PermissionsAndroid } from 'react-native';
import * as storage from 'expo-secure-store';
import native from '../../modules/brewpilot-lan/src/BrewPilotLanModule';
import { commandSession, MachineCommandRejected, type MachineRequest } from '@/lib/machine-commands';
import { hardwareId, lanIPv4 } from '@/lib/machine-identity';

export type LanCredential = { pin: string; bearer: string };
const key = (id: string) => `lan-v3.${id}`;

export async function loadEnrollment(id: string): Promise<LanCredential | undefined> {
  const raw = await storage.getItemAsync(key(id));
  if (!raw) return undefined;
  const { pin, bearer } = JSON.parse(raw);
  if (typeof pin === 'string' && /^[A-Za-z0-9+/]{43}=$/.test(pin) && typeof bearer === 'string' && /^[0-9a-f]{64}$/.test(bearer))
    return { pin, bearer };
  throw new Error('Invalid saved LAN enrollment');
}

export function saveEnrollment(id: string, credential: LanCredential) {
  return storage.setItemAsync(key(id), JSON.stringify(credential));
}

export async function allowLan() {
  if (!native) return false;
  if (!native.needsLocalNetworkPermission?.()) return true;
  const result = await PermissionsAndroid.request(PermissionsAndroid.PERMISSIONS.ACCESS_LOCAL_NETWORK);
  return result === 'granted';
}

let scan: Promise<{ identity: string; address: string }[]> | undefined;
export async function discoverLan() {
  if (!native) return [];
  const found = await (scan ??= native.discover().finally(() => { scan = undefined; }));
  return found.flatMap(({ identity, address: locator }) => {
    const id = hardwareId(identity);
    const address = locator.toLowerCase();
    if (!id || !(lanIPv4(address) || /^[a-z0-9-]+\.local\.?$/.test(address))) return [];
    return [{ id, name: identity === id ? undefined : identity, address }];
  });
}

export function lanConnection(address: string, credential: LanCredential, signal: AbortSignal) {
  const empty = new Uint8Array(0);
  let tail: Promise<unknown> = Promise.resolve();
  function exchange(route: 'status' | 'session' | 'command', body: Uint8Array = empty) {
    const run = tail.then(async () => {
      if (!native || signal.aborted) throw new Error('LAN connection ended');
      const value = await native.exchange(address, route, credential.pin, credential.bearer, fromByteArray(body));
      if (signal.aborted) throw new Error('LAN connection ended');
      return toByteArray(value);
    });
    tail = run.catch(() => {});
    return run;
  }
  const open = async () => commandSession(await exchange('session'), (frame) => exchange('command', frame));
  return {
    status: () => exchange('status'),
    async commands(): Promise<MachineRequest> {
      let send: MachineRequest | undefined = await open();
      return async (operation, payload) => {
        send ??= await open();
        try {
          return await send(operation, payload);
        } catch (error) {
          // Another client or a Wi-Fi restart can replace the LAN token. Preserve the stale
          // result for the caller (it can also mean an obsolete revision or live shot ID).
          if (error instanceof MachineCommandRejected && error.result === 4) send = undefined;
          throw error;
        }
      };
    },
  };
}
