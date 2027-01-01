// A bar towards a target, as fractions of its width. What comes after closed (the drip) is a part of its own.
// The mark leaves room for overshoot, and more of it widens the scale instead of running off the end.
export function progressParts(amount: number | null, target: number, closed = Infinity) {
  const reached = Math.max(0, amount ?? 0);
  const full = Math.max(target * 1.15, reached);
  return {
    fill: Math.min(reached, closed) / full,
    drip: Math.max(0, reached - closed) / full,
    target: target / full,
  };
}
