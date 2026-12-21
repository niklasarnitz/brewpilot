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

export function decodeEnrollment(bytes: Uint8Array) {
  if (bytes.length === 2 && bytes[0] === 1 && bytes[1] === 1) return undefined;
  if (bytes.length !== 98 || bytes[0] !== 1 || bytes[1] !== 0) throw new Error('LAN enrollment unavailable');
  const bearer = String.fromCharCode(...bytes.subarray(34));
  if (!/^[0-9a-f]{64}$/.test(bearer)) throw new Error('Invalid LAN enrollment');
  return { digest: bytes.slice(2, 34), bearer };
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
