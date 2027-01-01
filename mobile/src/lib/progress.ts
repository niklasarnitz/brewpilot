// A bar towards a target, as fractions of its width. What comes after closed (the drip) is a part of its own.
// room is how far the bar goes, as a multiple of the target. More overshoot widens the scale instead of running off the end.
export function progressParts(amount: number | null, target: number, closed = Infinity, room = 1.15) {
  const reached = Math.max(0, amount ?? 0);
  const full = Math.max(target * room, reached);
  return {
    fill: Math.min(reached, closed) / full,
    drip: Math.max(0, reached - closed) / full,
    target: target / full,
  };
}
