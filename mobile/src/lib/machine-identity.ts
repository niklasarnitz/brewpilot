export function hardwareId(identity?: string | null) {
  return /^[0-9a-f]{12}$/i.test(identity ?? '') ? identity?.toUpperCase() : undefined;
}

// Firmware advertises this fixed locator before the app can read BLE Info.
export function bleAdvertisedId(localName?: string | null) {
  return /^BrewPilot-(?:S27|M29)-([0-9a-f]{12})$/i.exec(localName ?? '')?.[1].toUpperCase();
}

export function lanIPv4(value: string) {
  const address = value.trim();
  const octets = address.split('.');
  if (octets.length === 4 && octets.every((part) => /^(0|[1-9][0-9]{0,2})$/.test(part) && Number(part) <= 255))
    return address;
}

export class LanEnrollmentRejected extends Error {
  readonly reason: 'identity' | 'unauthorized';

  constructor(reason: 'identity' | 'unauthorized') {
    super(reason === 'identity'
      ? 'Wi-Fi setup failed: the machine’s previously issued identity is missing or corrupt. The machine needs service.'
      : 'Wi-Fi setup requires an encrypted Bluetooth connection. Pair with the machine and try again.');
    this.reason = reason;
  }
}

export function decodeEnrollment(bytes: Uint8Array) {
  if (bytes.length === 1 && bytes[0] === 0) throw new LanEnrollmentRejected('unauthorized');
  if (bytes.length === 2 && bytes[0] === 1) {
    if (bytes[1] === 1 || bytes[1] === 2) return undefined;
    if (bytes[1] === 3) throw new LanEnrollmentRejected('identity');
  }
  if (bytes.length !== 98 || bytes[0] !== 1 || bytes[1] !== 0) throw new Error('LAN enrollment unavailable');
  const bearer = String.fromCharCode(...bytes.subarray(34));
  if (!/^[0-9a-f]{64}$/.test(bearer)) throw new Error('Invalid LAN enrollment');
  return { digest: bytes.slice(2, 34), bearer };
}

export function gattAuthorizationRejected(error: unknown) {
  if (typeof error !== 'object' || error === null) return false;
  // ATT insufficient authentication, authorization, key size, or encryption; Android GATT_AUTH_FAIL.
  return ('attErrorCode' in error && [5, 8, 12, 15].some((code) => code === error.attErrorCode))
    || ('androidErrorCode' in error && error.androidErrorCode === 0x89);
}

export async function pollLanEnrollment(
  read: () => Promise<Uint8Array>,
  pause: () => Promise<void>,
  check: () => void,
) {
  while (true) {
    check();
    const bytes = await read().catch((error: unknown) => {
      if (gattAuthorizationRejected(error)) throw new LanEnrollmentRejected('unauthorized');
      throw error;
    });
    const credentials = decodeEnrollment(bytes);
    if (credentials) return credentials;
    await pause();
  }
}

export type LanCredential = { pin: string; bearer: string };

export function decodeSavedLanEnrollment(raw: string | null): LanCredential | undefined {
  // SecureStore returns null only when the entry is absent. Even an empty entry needs confirmation.
  if (raw === null) return undefined;
  const value = JSON.parse(raw);
  const pin = value?.pin;
  const bearer = value?.bearer;
  if (typeof pin === 'string' && /^[A-Za-z0-9+/]{43}=$/.test(pin) && typeof bearer === 'string' && /^[0-9a-f]{64}$/.test(bearer))
    return { pin, bearer };
  throw new Error('Invalid saved LAN enrollment');
}

export async function updateLanEnrollment<T>(
  saved: { value: T | undefined } | undefined,
  confirmed: boolean,
  signal: AbortSignal,
  readBle: () => Promise<T>,
  save: (value: T) => Promise<void>,
): Promise<T | undefined> {
  // A missing entry may enroll once. A corrupt entry or failed read is not a missing entry.
  if (signal.aborted || (!confirmed && (!saved || saved.value !== undefined))) return undefined;
  const value = await readBle();
  if (signal.aborted) return undefined;
  await save(value);
  return value;
}
