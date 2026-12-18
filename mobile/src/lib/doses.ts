// Flow meter calibration is in pulses per litre; 1 g of water is 1 ml.
export function toMl(pulses: number, perLitre: number) {
  return (pulses * 1000) / perLitre;
}

export function toPulses(ml: number, perLitre: number) {
  return Math.round((ml * perLitre) / 1000);
}

export function formatDose(pulses: number, perLitre: number | null) {
  return perLitre ? toMl(pulses, perLitre).toFixed(1) : String(pulses);
}

// Pulses for a typed dose, or 0 when it is not a valid 1-9999 pulse target.
export function parseDose(text: string, perLitre: number | null) {
  const value = text.trim().replace(',', '.');
  if (!(perLitre ? /^\d{1,4}(\.\d)?$/ : /^\d{1,4}$/).test(value)) return 0;
  const pulses = perLitre ? toPulses(Number(value), perLitre) : Number(value);
  return pulses >= 1 && pulses <= 9999 ? pulses : 0;
}

// The text of each dose field: millilitres with a calibration, else pulses. Empty when unset.
export function doseDrafts(pulses: number[], perLitre: number | null) {
  return pulses.map((p) => (p ? formatDose(p, perLitre) : ''));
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
