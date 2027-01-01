export function hardwareId(identity?: string | null) {
  return /^[0-9a-f]{12}$/i.test(identity ?? '') ? identity?.toUpperCase() : undefined;
}

export const models = { S27: 'Rancilio S27', M29: 'La Cimbali M29 Select' } as const;

// Firmware advertises this fixed locator before the app can read BLE Info. It is also the name of a machine without an own one.
const locator = /^BrewPilot-(S27|M29)-([0-9a-f]{12})$/i;

export function bleAdvertisedId(localName?: string | null) {
  return locator.exec(localName ?? '')?.[2].toUpperCase();
}

type Machine = Readonly<{ id: string; name?: string }>;

// The fixed locator of a machine, which also stands for a blank name.
export const advertisedName = (id: string, model: string) => `BrewPilot-${model === models.M29 ? 'M29' : 'S27'}-${id}`;

// Empty for a machine that was never named. Home Assistant can store outer spaces, which nobody sees.
export const ownName = (name = '') => locator.test(name) ? '' : name.trim();

export function machineLabel({ name = '' }: Pick<Machine, 'name'>) {
  const model = locator.exec(name)?.[1].toUpperCase();
  return model ? models[model as keyof typeof models] : name.trim() || 'BrewPilot';
}

// Only the ID tells machines with the same name apart.
export function sharesLabel(machine: Machine, known: readonly Machine[]) {
  return known.some((other) => other.id !== machine.id && machineLabel(other) === machineLabel(machine));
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
