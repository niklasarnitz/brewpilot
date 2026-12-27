export function hardwareId(identity?: string | null) {
  return /^[0-9a-f]{12}$/i.test(identity ?? '') ? identity?.toUpperCase() : undefined;
}

// Firmware advertises this fixed locator before the app can read BLE Info.
export function bleAdvertisedId(localName?: string | null) {
  return /^BrewPilot-(?:S27|M29)-([0-9a-f]{12})$/i.exec(localName ?? '')?.[1].toUpperCase();
}

export function gattAuthorizationRejected(error: unknown) {
  if (typeof error !== 'object' || error === null) return false;
  // ATT insufficient authentication, authorization, key size, or encryption; Android GATT_AUTH_FAIL.
  return ('attErrorCode' in error && [5, 8, 12, 15].some((code) => code === error.attErrorCode))
    || ('androidErrorCode' in error && error.androidErrorCode === 0x89);
}

export function pairingRejected(error: unknown) {
  // ATT insufficient authentication, key size, or encryption.
  return typeof error === 'object' && error !== null && 'attErrorCode' in error
    && [5, 12, 15].some((code) => code === error.attErrorCode);
}
