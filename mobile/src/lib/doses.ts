type Weighed = { amount: number; tenths: number; flow: number };

// A read-back replaces only fields whose saved value actually changed.
export function reconcileDoseFields(drafts: string[], previous: string[], current: string[]) {
  return current.map((value, index) => value === previous[index] ? drafts[index] : value);
}

// The weight in 0.1 g that a target pours: the weighed shot plus the measured flow (micrograms per
// pulse or ms) for the difference. Undefined without a measured flow or target, or below 1.0 g.
export function weighedTenths({ amount, tenths, flow }: Weighed, target: number) {
  if (!flow || !target) return undefined;
  const current = tenths + ((target - amount) * flow) / 100000;
  return current < 10 ? undefined : current;
}

// The target that pours a wanted weight in 0.1 g, given a measured flow.
export function weighedTarget({ amount, tenths, flow }: Weighed, wanted: number) {
  return Math.max(1, Math.round(amount + ((wanted - tenths) * 100000) / flow));
}
