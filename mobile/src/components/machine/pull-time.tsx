import Animated, { useAnimatedStyle, useDerivedValue, withTiming } from 'react-native-reanimated';
import { Text } from '@/components/ui/text';
import { usePullSeconds } from '@/hooks/use-pull-seconds';
import type { Pull } from '@/lib/pulls';

// Counts while the pull runs. Its end only stops and dims the time, until the machine sends the one it recorded.
export function PullTime({ pull, recorded }: Readonly<{ pull: Pull; recorded?: number }>) {
  const counted = usePullSeconds(pull);
  const ended = pull.end !== undefined;
  const opacity = useDerivedValue(() => withTiming(ended ? 0.7 : 1, { duration: 600 }));
  const fade = useAnimatedStyle(() => ({ opacity: opacity.value }));
  const seconds = recorded ?? counted;
  return (
    <Animated.View style={fade}>
      <Text accessibilityLabel={`${Math.floor(seconds)} seconds`} className="tabular-nums" variant="headline">
        {seconds.toFixed(1)} s
      </Text>
    </Animated.View>
  );
}
