import { useEffect, useState } from 'react';
import Animated, { useAnimatedStyle, useDerivedValue, withTiming } from 'react-native-reanimated';
import { Text } from '@/components/ui/text';
import type { Pull } from '@/lib/pulls';

// Counts while the pull runs. Its end only stops and dims the time, so the number stays where it was.
export function PullTime({ pull: { start, end } }: Readonly<{ pull: Pull }>) {
  const [now, setNow] = useState(Date.now);
  const ended = end !== undefined;
  useEffect(() => {
    if (ended) return;
    const timer = setInterval(() => setNow(Date.now()), 100);
    return () => clearInterval(timer);
  }, [ended]);
  const opacity = useDerivedValue(() => withTiming(ended ? 0.7 : 1, { duration: 600 }));
  const fade = useAnimatedStyle(() => ({ opacity: opacity.value }));
  const seconds = Math.max(0, (end ?? now) - start) / 1000;
  return (
    <Animated.View style={fade}>
      <Text accessibilityLabel={`${Math.floor(seconds)} seconds`} variant="headline" className="tabular-nums">
        {seconds.toFixed(1)} s
      </Text>
    </Animated.View>
  );
}
