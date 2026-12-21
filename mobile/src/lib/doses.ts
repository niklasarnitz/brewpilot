// Flow meter calibration is in pulses per litre; 1 g of water is 1 ml.
export function toMl(pulses: number, perLitre: number) {
  return (pulses * 1000) / perLitre;
}

export function toPulses(ml: number, perLitre: number) {
  return Math.round((ml * perLitre) / 1000);
}

export function formatDose(pulses: number, perLitre: number | null) {
  // Above ten pulses per ml, rounding to tenths can change a saved dose on re-entry.
  if (!perLitre) return String(pulses);
  return toMl(pulses, perLitre).toFixed(perLitre > 10000 ? 2 : 1);
}

// Zero means the input cannot be stored as a positive flow-meter count.
export function parseDose(text: string, perLitre: number | null) {
  const value = text.trim().replace(',', '.');
  if (!(perLitre ? /^\d+(\.\d+)?$/ : /^\d+$/).test(value)) return 0;
  const pulses = perLitre ? toPulses(Number(value), perLitre) : Number(value);
  return pulses > 0 && pulses <= 0xffffffff ? pulses : 0;
}

// The text of each dose field: millilitres with a calibration, else pulses. Empty when unset.
export function doseDrafts(pulses: number[], perLitre: number | null) {
  return pulses.map((p) => (p ? formatDose(p, perLitre) : ''));
}

// A read-back replaces only fields whose saved value actually changed.
export function reconcileDoseFields(drafts: string[], previous: string[], current: string[]) {
  return current.map((value, index) => value === previous[index] ? drafts[index] : value);
}

// Which flow meter calibrations the dose form uses: ml of the first calibrated active group
// (its pulses per litre), else pulses. other is group 2's calibration when group 1 sets the unit.
export function doseUnit(perLitre: number[], active: boolean[]) {
  const calibrated = perLitre.map((p, i) => (active[i] && p ? p : null));
  const unit = calibrated.findIndex((p) => p !== null);
  return {
    calibrated,
    perLitre: unit < 0 ? null : calibrated[unit],
    other: unit === 0 ? calibrated[1] : null,
  };
}
