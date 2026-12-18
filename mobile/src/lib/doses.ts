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
