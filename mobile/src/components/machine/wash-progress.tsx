import { Canvas, Group as Clip, rect, RoundedRect, rrect } from '@shopify/react-native-skia';
import { type ComponentProps, useCallback, useMemo, useState } from 'react';
import { type LayoutChangeEvent, View } from 'react-native';
import type { Cleaning } from '@/ble/machine-settings';
import type { Snapshot } from '@/ble/protocol';
import { Text } from '@/components/ui/text';
import { usePullSeconds } from '@/hooks/use-pull-seconds';
import { washParts, washProgress } from '@/lib/backflush';
import { formatDuration } from '@/lib/format';
import type { Wash } from '@/lib/pulls';

// Skia cannot draw platform colors. These match the ProgressBar.
const flushColor = '#0A84FF';
const pauseColor = '#8EC5FF';
const trackColor = '#8E8E9340';
const height = 16;
const thick = 12;
const thin = 4;
const gap = 2;

type Parts = ReturnType<typeof washParts>['flushes'];

function Segments({ parts, width, size, color }: Readonly<{ color: string; parts: Parts; size: number; width: number }>) {
  return parts.map(({ start, width: part }) => {
    const full = part * width;
    // Many short washes leave no room for gaps.
    const length = full > 3 * gap ? full - gap : full;
    return (
      <RoundedRect key={start} color={color} height={size} r={Math.min(size, length) / 2} width={length}
        x={start * width} y={(height - size) / 2} />
    );
  });
}

// The part that has run. The clip is as long as the bar, so its end is round at any length.
function Filled({ amount, ...segments }: ComponentProps<typeof Segments> & Readonly<{ amount: number }>) {
  const { size, width } = segments;
  return (
    <Clip clip={rrect(rect((amount - 1) * width, (height - size) / 2, width, size), size / 2, size / 2)}>
      <Segments {...segments} />
    </Clip>
  );
}

// The whole program: thick parts are flushes, thin parts are pauses.
function WashBar({ cleaning: { pumpMs, pauseMs, cycles }, amount, label }: Readonly<{ amount: number; cleaning: Cleaning; label: string }>) {
  const [width, setWidth] = useState(0);
  const measure = useCallback((e: LayoutChangeEvent) => setWidth(e.nativeEvent.layout.width), []);
  const { flushes, pauses } = useMemo(() => washParts({ pumpMs, pauseMs, cycles }), [pumpMs, pauseMs, cycles]);
  return (
    <View accessibilityLabel={label} accessible className="h-4" onLayout={measure}>
      {width > 0 && (
        <Canvas style={{ width, height }}>
          <Segments color={trackColor} parts={flushes} size={thick} width={width} />
          <Segments color={trackColor} parts={pauses} size={thin} width={width} />
          <Filled amount={amount} color={flushColor} parts={flushes} size={thick} width={width} />
          <Filled amount={amount} color={pauseColor} parts={pauses} size={thin} width={width} />
        </Canvas>
      )}
    </View>
  );
}

// A running backflush. Without wash the app has not seen a flush or pause begin, so the time waits for the next one.
export function WashProgress({ group, cleaning, wash, narrow }: Readonly<{
  cleaning?: Cleaning;
  group: Snapshot['groups'][number];
  narrow: boolean; // Only the bare time fits, below the phase.
  wash?: Wash;
}>) {
  const seconds = usePullSeconds(wash ? { start: wash.start } : { start: 0, end: 0 });
  const progress = cleaning && washProgress(cleaning, group, wash, seconds * 1000);
  const left = progress && wash && formatDuration(Math.ceil((progress.total - progress.done) / 1000));
  return (
    <>
      <View className={narrow ? undefined : 'flex-row flex-wrap items-baseline justify-between gap-x-2'}>
        <Text tone={group.extracting ? 'accent' : 'text'} variant="headline">{group.extracting ? 'Flushing' : 'Paused'}</Text>
        {progress && (
          <Text accessibilityLabel={left && `Ends in ${left}`} tone="muted" variant="detail">
            {left ? `${narrow ? '' : 'Ends in '}${left}` : ' '}
          </Text>
        )}
      </View>
      {progress && (
        <WashBar amount={progress.done / progress.total} cleaning={cleaning} label={`Wash ${group.cycle} of ${cleaning.cycles}`} />
      )}
    </>
  );
}
