import { fromByteArray, toByteArray } from 'base64-js';
import { PermissionsAndroid } from 'react-native';
import * as storage from 'expo-secure-store';
import native from '../../modules/brewpilot-lan/src/BrewPilotLanModule';
import { FirmwareHttpError } from '@/lib/lan-firmware';
import { machineLanRequests } from '@/lib/machine-commands';
import { decodeSavedLanEnrollment, hardwareId, lanIPv4, type LanCredential } from '@/lib/machine-identity';

const key = (id: string) => `lan-v3.${id}`;
const connect = machineLanRequests();

export async function loadEnrollment(id: string): Promise<LanCredential | undefined> {
  return decodeSavedLanEnrollment(await storage.getItemAsync(key(id)));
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
  scan ??= native.discover().finally(() => { scan = undefined; });
  const found = await scan;
  return found.flatMap(({ identity, address: locator }) => {
    const id = hardwareId(identity);
    const address = locator.toLowerCase();
    if (!id || !(lanIPv4(address) || /^[a-z0-9-]+\.local\.?$/.test(address))) return [];
    return [{ id, address }];
  });
}

export function lanConnection(id: string, address: string, credential: LanCredential, signal: AbortSignal) {
  return connect(id, signal, async (route, body) => {
    if (!native) throw new Error('LAN connection ended');
    const firmwareAction = route === 'firmwareInstall' || route === 'firmware/check';
    const reply = await native.exchange(address, route, credential.pin, credential.bearer, fromByteArray(body));
    if (reply.status !== (firmwareAction ? 202 : 200)) {
      if (route === 'firmware' || firmwareAction) throw new FirmwareHttpError(reply.status);
      throw new Error('LAN request failed');
    }
    return toByteArray(reply.body);
  });
}
