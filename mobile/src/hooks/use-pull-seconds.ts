import { useEffect, useState } from 'react';
import type { Pull } from '@/lib/pulls';

// Counts while the pull runs and stops at its end.
export function usePullSeconds({ start, end }: Pull) {
  const [now, setNow] = useState(Date.now);
  const ended = end !== undefined;
  useEffect(() => {
    if (ended) return;
    const timer = setInterval(() => setNow(Date.now()), 100);
    return () => clearInterval(timer);
  }, [ended]);
  return Math.max(0, (end ?? now) - start) / 1000;
}
