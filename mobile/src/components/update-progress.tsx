import { useEffect } from 'react';
import { ScrollView, View } from 'react-native';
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
      <Path path={ticks} color="#52606e" style="stroke" strokeWidth={1.5} strokeCap="round" />
      <Circle c={center} r={112} color="#192533" style="stroke" strokeWidth={12} />
      <Group origin={center} transform={transform}>
        <Path
          path={ring}
          end={preparing ? 0.25 : end}
          style="stroke"
          strokeWidth={12}
          strokeCap="round"
        >
          <SweepGradient c={center} colors={[accent, '#64b5ff', accent]} />
        </Path>
        <Circle c={tip} r={13} color={accent}>
          <BlurMask blur={10} style="normal" />
        </Circle>
        <Circle c={tip} r={5} color="white" />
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
  const { seconds } = progress;
  const eta = seconds >= 60 ? `${Math.floor(seconds / 60)}m ${seconds % 60}s` : `${seconds}s`;
  return `About ${eta} left`;
}

export function Installation({ progress, version }: Readonly<{ progress: UpdateProgress; version: string }>) {
  useKeepAwake();
  const done = progress.phase === 'installed';
  const fraction = progressFraction(progress);
  const percent = fraction === undefined ? undefined : Math.floor(fraction * 100);
  const title = titles[progress.phase];
  return (
    <ScrollView contentContainerClassName="grow items-center justify-center gap-8 px-4 py-8">
      <View className="items-center gap-2">
        <Text tone="muted" className="text-center font-medium">
          BrewPilot {version}
        </Text>
        <Text accessibilityRole="header" variant="title" className="text-center">
          {title}
        </Text>
      </View>
      <View
        accessible
        accessibilityRole="progressbar"
        accessibilityLabel={title}
        accessibilityValue={
          percent === undefined ? { text: title } : { now: percent, min: 0, max: 100 }
        }
      >
        <Dial fraction={fraction} />
        <View className="absolute inset-0 items-center justify-center gap-2 px-12">
          {done && (
            <Canvas style={{ width: 80, height: 80 }}>
              <Path
                path="M12 42 L32 62 L69 20"
                color={success}
                style="stroke"
                strokeWidth={7}
                strokeJoin="round"
                strokeCap="round"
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
              maxFontSizeMultiplier={1.2}
              variant="hero"
              className="tabular-nums"
            >
              {percent}%
            </Text>
          )}
        </View>
      </View>
      <View className="max-w-xs items-center gap-3">
        <Text variant="headline" className="text-center tabular-nums">
          {timeRemaining(progress)}
        </Text>
        <Text tone="muted" className="text-center">
          Keep the machine powered on and stay nearby with the app open until it restarts.
        </Text>
      </View>
    </ScrollView>
  );
}
