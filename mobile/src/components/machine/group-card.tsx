import type { ReactNode } from 'react';
import { View } from 'react-native';
import type { MachineSettings } from '@/ble/machine-settings';
import { buttons, type Snapshot } from '@/ble/protocol';
import { Panel } from '@/components/machine/panel';
import { PullTime } from '@/components/machine/pull-time';
import { ScaleStatus } from '@/components/machine/scale-status';
import { WashProgress } from '@/components/machine/wash-progress';
import { Card } from '@/components/ui/card';
import { ProgressBar } from '@/components/ui/progress-bar';
import { Text } from '@/components/ui/text';
import { usePullSeconds } from '@/hooks/use-pull-seconds';
import { doseName, runningTarget } from '@/lib/doses';
import { secondsText, tenths } from '@/lib/format';
import type { Pull } from '@/lib/pulls';
import type { scaleReading } from '@/lib/scales';
import { pulseCount } from '@/lib/shot-format';

type Group = Snapshot['groups'][number];

function groupStatus(group: Group, programming: boolean) {
  if (programming) return 'Programming';
  if (group.extracting) return 'Extracting';
  if (group.settling) return 'Settling';
  return group.taring ? 'Taring' : 'Idle';
}

function groupDetail(group: Group, button: string, programming: boolean, settings?: MachineSettings) {
  if (button === 'None') return programming ? 'Press a dose key' : 'No dose';
  return doseName(settings, buttons.indexOf(button));
}

function TimeBar({ pull, target }: Readonly<{ pull: Pull; target: number }>) {
  return <ProgressBar amount={usePullSeconds(pull) * 1000} target={target} />;
}

// How far the shot is: by weight, by time or by pulses, whichever ends it. A scale in use always shows its weight.
function Progress({ group, target, scale, meters, pull }: Readonly<{
  group: Group;
  meters: boolean;
  pull?: Pull;
  scale?: ReturnType<typeof scaleReading>;
  target: ReturnType<typeof runningTarget>;
}>) {
  const pouring = group.extracting && !group.cycle;
  const grams = target?.unit === 'grams' ? target.amount : undefined;
  let amount: ReactNode;
  if (pouring && target?.unit === 'time') amount = (
    <>
      <Text tone="muted" variant="detail">Target {secondsText(target.amount)} s</Text>
      {pull && <TimeBar pull={pull} target={target.amount} />}
    </>
  );
  else if (pouring && meters && !grams) amount = (
    <>
      <Text variant="detail">{pulseCount(group.pulses, group.target)}</Text>
      {!!group.target && <ProgressBar amount={group.pulses} target={group.target} />}
    </>
  );
  return (
    <>
      {scale && <ScaleStatus {...scale} caption={grams ? `Target ${tenths(grams)} g` : undefined} />}
      {scale && scale.grams !== null && !!grams && <ProgressBar amount={scale.grams * 10} target={grams} />}
      {amount}
    </>
  );
}

export function GroupCard({ group, button, number, twoGroups, programming, learning, settings, scale, meters, pull, recorded, washPhase }: Readonly<{
  button: string; // Of the running shot, or of the one still dripping.
  group: Group;
  learning: boolean; // The shot teaches a dose, so its old target does not count.
  meters: boolean;
  number: number;
  programming: boolean; // At the keypad.
  pull?: Pull; // Only to show its time.
  recorded?: number;
  scale?: ReturnType<typeof scaleReading>;
  settings?: MachineSettings;
  twoGroups: boolean;
  washPhase?: number; // When the current flush or pause began.
}>) {
  const running = group.extracting && !group.cycle;
  return (
    <Card className="flex-1" spacing={1.5}>
      {twoGroups && <Text tone="muted" variant="detail">Group {number}</Text>}
      <Panel dual={twoGroups} group={group} />
      {group.cycle ? (
        <WashProgress cleaning={settings?.cleaningState === 'ready' ? settings.cleaning : undefined} group={group}
          narrow={twoGroups} phaseStart={washPhase} />
      ) : (
        <>
          {/* One line, so that the label cannot push the time below it. */}
          <View className="flex-row items-end gap-2">
            <Text className="flex-1" numberOfLines={1} tone={group.extracting || programming ? 'accent' : 'text'} variant="headline">
              {groupStatus(group, programming)}
            </Text>
            {pull && !running && <Text tone="muted" variant="detail">Last shot</Text>}
          </View>
          <View className="min-h-6 flex-row items-start gap-2">
            <Text className="flex-1 pt-0.5" tone="muted" variant="detail">{groupDetail(group, button, programming, settings)}</Text>
            {pull && <PullTime key={pull.start} pull={pull} recorded={recorded} />}
          </View>
        </>
      )}
      <Progress group={group} meters={meters} pull={running ? pull : undefined} scale={scale}
        target={runningTarget({ ...group, button }, settings, learning)} />
    </Card>
  );
}
