import {
  BlurMask,
  Canvas,
  Circle,
  Group,
  Path,
  SweepGradient,
  vec,
} from '@shopify/react-native-skia';
import { useKeepAwake } from 'expo-keep-awake';
import { useEffect } from 'react';
import { ScrollView, View } from 'react-native';
import {
  Easing,
  useDerivedValue,
  useReducedMotion,
  useSharedValue,
  withRepeat,
  withTiming,
} from 'react-native-reanimated';
import type { UpdateProgress } from '@/ble/ota';
import { Text } from '@/components/ui/text';
import { VStack } from '@/components/ui/vstack';
import { formatDuration } from '@/lib/format';

// Skia cannot draw platform colors, so the dial uses the dark-mode system blue and green.
const accent = '#0a84ff';
const success = '#30d158';

const center = vec(144, 144);
const ring = 'M144 32 A112 112 0 1 1 144 256 A112 112 0 1 1 144 32';
const ticks = Array.from({ length: 60 }, (_, i) => {
  const angle = (i * Math.PI) / 30;
  const point = (r: number) => `${144 + r * Math.cos(angle)} ${144 + r * Math.sin(angle)}`;
  return `M${point(127)} L${point(i % 5 ? 130 : 135)}`;
}).join(' ');

const titles = {
  download: 'Downloading firmware',
  waiting: 'Preparing machine',
  transfer: 'Installing firmware',
  installed: 'Firmware installed',
};

function Dial({ fraction }: Readonly<{ fraction?: number }>) {
  const reduced = useReducedMotion();
  const end = useSharedValue(0);
  const rotation = useSharedValue(0);
  const preparing = fraction === undefined;
  useEffect(() => {
    rotation.set(
      preparing && !reduced
        ? withRepeat(withTiming(2 * Math.PI, { duration: 1500, easing: Easing.linear }), -1)
        : 0,
    );
  }, [preparing, reduced, rotation]);
  useEffect(() => {
    if (fraction === undefined) return;
    end.set(reduced ? fraction : withTiming(fraction, { duration: 220, easing: Easing.linear }));
  }, [end, fraction, reduced]);
  const transform = useDerivedValue(() => [{ rotate: rotation.get() }]);
  const tip = useDerivedValue(() => {
    const angle = (preparing ? 0.25 : end.get()) * 2 * Math.PI;
    return vec(144 + 112 * Math.sin(angle), 144 - 112 * Math.cos(angle));
  });
  return (
    <Canvas style={{ width: 288, height: 288 }}>
      <Path color="#52606e" path={ticks} strokeCap="round" strokeWidth={1.5} style="stroke" />
      <Circle c={center} color="#192533" r={112} strokeWidth={12} style="stroke" />
      <Group origin={center} transform={transform}>
        <Path
          end={preparing ? 0.25 : end}
          path={ring}
          strokeCap="round"
          strokeWidth={12}
          style="stroke"
        >
          <SweepGradient c={center} colors={[accent, '#64b5ff', accent]} />
        </Path>
        <Circle c={tip} color={accent} r={13}>
          <BlurMask blur={10} style="normal" />
        </Circle>
        <Circle c={tip} color="white" r={5} />
      </Group>
    </Canvas>
  );
}

function progressFraction(progress: UpdateProgress) {
  if (progress.phase === 'transfer') return progress.fraction;
  return progress.phase === 'installed' ? 1 : undefined;
}

function timeRemaining(progress: UpdateProgress) {
  if (progress.phase === 'installed') return 'Waiting for restart…';
  if (progress.phase !== 'transfer' || !progress.seconds) return 'Estimating time remaining…';
  return `About ${formatDuration(progress.seconds)} left`;
}

export function Installation({ progress, version }: Readonly<{ progress: UpdateProgress; version: string }>) {
  useKeepAwake();
  const done = progress.phase === 'installed';
  const fraction = progressFraction(progress);
  const percent = fraction === undefined ? undefined : Math.floor(fraction * 100);
  const title = titles[progress.phase];
  return (
    <ScrollView contentContainerClassName="grow items-center justify-center gap-8 px-4 py-8">
      <VStack className="items-center" spacing={2}>
        <Text className="text-center font-medium" tone="muted">
          BrewPilot {version}
        </Text>
        <Text accessibilityRole="header" className="text-center" variant="title">
          {title}
        </Text>
      </VStack>
      <View
        accessibilityLabel={title}
        accessibilityRole="progressbar"
        accessibilityValue={
          percent === undefined ? { text: title } : { now: percent, min: 0, max: 100 }
        }
        accessible
      >
        <Dial fraction={fraction} />
        <VStack className="absolute inset-0 items-center justify-center px-12" spacing={2}>
          {done && (
            <Canvas style={{ width: 80, height: 80 }}>
              <Path
                color={success}
                path="M12 42 L32 62 L69 20"
                strokeCap="round"
                strokeJoin="round"
                strokeWidth={7}
                style="stroke"
              />
            </Canvas>
          )}
          {percent === undefined && (
            <Text variant="headline">
              {progress.phase === 'download' ? 'Download' : 'Connecting'}
            </Text>
          )}
          {!done && percent !== undefined && (
            <Text
              key="percent"
              className="tabular-nums"
              maxFontSizeMultiplier={1.2}
              variant="hero"
            >
              {percent}%
            </Text>
          )}
        </VStack>
      </View>
      <VStack className="max-w-xs items-center">
        <Text className="text-center tabular-nums" variant="headline">
          {timeRemaining(progress)}
        </Text>
        <Text className="text-center" tone="muted">
          Keep the machine powered on and stay nearby with the app open until it restarts.
        </Text>
      </VStack>
    </ScrollView>
  );
}
