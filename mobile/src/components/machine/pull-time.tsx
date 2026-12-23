import { useEffect, useState } from 'react';
import { Text } from '@/components/ui/text';

// start is Unix ms. The page shows this only while the machine reports the pull as running.
export function PullTime({ start }: Readonly<{ start: number }>) {
  const [now, setNow] = useState(Date.now);
  useEffect(() => {
    const timer = setInterval(() => setNow(Date.now()), 100);
    return () => clearInterval(timer);
  }, []);
  const seconds = Math.max(0, now - start) / 1000;
  return (
    <Text accessibilityLabel={`${Math.floor(seconds)} seconds`} variant="headline" className="tabular-nums">
      {seconds.toFixed(1)} s
    </Text>
  );
}
