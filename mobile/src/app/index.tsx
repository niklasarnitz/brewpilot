import { use } from 'react';
import { ScrollView, View } from 'react-native';
import { buttons, hasTwoGroups } from '@/ble/protocol';
import { FinishedShot } from '@/components/machine/finished-shot';
import { GroupCard } from '@/components/machine/group-card';
import { LiveShot } from '@/components/machine/live-shot';
import { ScaleStatus } from '@/components/machine/scale-status';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { LinkRow, Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLargeText } from '@/hooks/use-large-text';
import { activitiesFor } from '@/lib/activities';
import { cleaningDue } from '@/lib/cleaning';
import { doseName } from '@/lib/doses';
import { currentFaults } from '@/lib/faults';
import { recordedSeconds } from '@/lib/pulls';
import { placeScales, scaleReading } from '@/lib/scales';
import { weightsOf } from '@/lib/shots';

export default function Dashboard() {
  const session = use(MachineContext)!;
  const { snapshot, balance, check, reconnecting, pulls, live, finishedShots, closeFinishedShot, shots, settings } = session;
  const targetWeights = settings?.doseState === 'loaded' && settings.mode === 1 ? settings.targets : undefined;
  const largeText = useLargeText();
  const state = snapshot!;
  const { groups, tea, filling, meters } = state;
  const activities = activitiesFor(state);
  const twoGroups = hasTwoGroups(state);
  const status = reconnecting ? 'Reconnecting…' : activities.join(' · ') || 'Idle';
  const activityTone = activities.length ? 'live' : 'muted';
  const lastShots = finishedShots.filter(({ closed, curve }) => !closed && weightsOf(curve).length > 0);
  const faults = reconnecting ? [] : currentFaults({ snapshot: state, settings, balance, active: check.faults });
  const due = cleaningDue(state, check.counters);
  const paired = !!settings?.scale;
  const scales = placeScales(balance?.groups ?? [], {
    mode: balance?.mode ?? 0, twoGroups, separate: paired ? check.assignments && !!check.assignments.secondary : false,
  });
  const reading = (scale?: (typeof scales)['shared']) => scale && scaleReading({ ...scale, monitorLost: balance?.monitorLost }, paired);
  const sharedScale = reading(scales.shared);
  return (
    <ScrollView
      className="bg-page"
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 pb-5 ios:px-5"
    >
      <TabHeader title="Machine" />
      <Text accessibilityLiveRegion="polite" className="font-medium">
        <Text tone={reconnecting ? 'error' : activityTone}>● </Text>
        {status}
      </Text>
      {faults.length > 0 && (
        <Card className="gap-2" accessibilityLiveRegion="polite">
          <Text variant="headline" tone="error">Machine warnings</Text>
          {faults.map((fault) => (
            <Text key={fault} variant="detail" selectable>{fault}</Text>
          ))}
        </Card>
      )}
      {due.length > 0 && (
        <Card className="py-2">
          <LinkRow label="Cleaning due" detail={due.join('\n')} tone="error" href="/settings/cleaning" withAnchor />
        </Card>
      )}
      <View className={largeText ? 'gap-3' : 'flex-row gap-3'}>
        {groups.map((g, i) => {
          if (!g.enabled) return null;
          const number = i + 1;
          const running = g.extracting && !g.cycle;
          // The list of live shots keeps the shot until it is a finished one.
          const shot = [...live, ...finishedShots].find(({ group }) => group === number);
          const pull = pulls[i] ?? (running ? live.find(({ group }) => group === number) : undefined);
          const showTime = !!pull && (running ? !reconnecting : !lastShots.some(({ group }) => group === number));
          const programming = state.programming === `Group ${number}`;
          return (
            <GroupCard key={number} group={g} number={number} twoGroups={twoGroups} programming={programming}
              // Outside Brew by weight, a group only weighs for Program by weight.
              learning={programming || (balance?.mode !== 1 && !!balance && balance.groups[i].phase !== 'idle')}
              button={g.settling && g.button === 'None' ? buttons[shot?.button ?? -1] ?? 'None' : g.button}
              settings={settings} scale={reading(scales.groups[i])} meters={meters} pull={showTime ? pull : undefined}
              recorded={pull && !running ? recordedSeconds(pull, number, finishedShots, shots) : undefined} />
          );
        })}
      </View>
      {sharedScale && <Card><ScaleStatus {...sharedScale} /></Card>}
      <Card className="py-2.5">
        <Rows>
          <Row label="Boiler" value={filling ? 'Filling' : 'Idle'} tone={filling ? 'accent' : 'muted'} />
          <Row label="Hot water" value={tea ? 'Dispensing' : 'Idle'} tone={tea ? 'accent' : 'muted'} />
        </Rows>
      </Card>
      {live.map((shot) => (
        <LiveShot key={shot.group} shot={shot} name={doseName(settings, shot.button)} twoGroups={twoGroups}
          targetWeight={(targetWeights?.[shot.button] ?? 0) / 10} />
      ))}
      {lastShots.map((shot) => (
        <FinishedShot key={shot.key} shot={shot} record={shots.find(({ key }) => key === shot.key)}
          name={doseName(settings, shot.button)} twoGroups={twoGroups} targetWeight={targetWeights?.[shot.button] ?? 0} close={closeFinishedShot} />
      ))}
    </ScrollView>
  );
}
