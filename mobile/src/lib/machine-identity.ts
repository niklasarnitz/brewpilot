export function hardwareId(identity?: string | null) {
  return /^[0-9a-f]{12}$/i.test(identity ?? '') ? identity?.toUpperCase() : undefined;
}

export const models = { S27: 'Rancilio S27', M29: 'La Cimbali M29 Select' } as const;

// Firmware advertises this fixed locator before the app can read BLE Info. With the machine's own ID it is also
// the name of a machine without an own one.
const locator = /^BrewPilot-(S27|M29)-([0-9a-f]{12})$/i;

export function bleAdvertisedId(localName?: string | null) {
  return locator.exec(localName ?? '')?.[2].toUpperCase();
}

export type Machine = Readonly<{ id: string; model?: keyof typeof models; name?: string }>;

function factoryModel({ id, name, model }: Machine) {
  // Before the first connection we only have the advertised locator.
  if (model) return name === `BrewPilot-${model}-${id}` ? models[model] : undefined;
  if (bleAdvertisedId(name) !== id) return undefined;
  return name?.toUpperCase().startsWith('BREWPILOT-S27-') ? models.S27 : models.M29;
}

// Empty for a machine that was never named. Home Assistant can store outer spaces, which nobody sees.
export const ownName = (machine: Machine) => factoryModel(machine) ? '' : machine.name?.trim() ?? '';

export function machineLabel(machine: Machine) {
  return factoryModel(machine) ?? (machine.name?.trim() || 'BrewPilot');
}

// Only the ID tells machines with the same name apart.
export function sharesLabel(machine: Machine, known: readonly Machine[]) {
  return known.some((other) => other.id !== machine.id && machineLabel(other) === machineLabel(machine));
}

export function gattAuthorizationRejected(error: unknown) {
  if (typeof error !== 'object' || error === null) return false;
  // ATT insufficient authentication, authorization, key size, or encryption; Android GATT_AUTH_FAIL.
  return ('attErrorCode' in error && typeof error.attErrorCode === 'number' && [5, 8, 12, 15].includes(error.attErrorCode))
    || ('androidErrorCode' in error && error.androidErrorCode === 0x89);
}

export function pairingRejected(error: unknown) {
  // ATT insufficient authentication, key size, or encryption.
  return typeof error === 'object' && error !== null && 'attErrorCode' in error
    && typeof error.attErrorCode === 'number' && [5, 12, 15].includes(error.attErrorCode);
}
