import { View } from 'react-native';
import { buttons, hasTwoGroups } from '@/ble/protocol';
import { FinishedShot } from '@/components/machine/finished-shot';
import { GroupCard } from '@/components/machine/group-card';
import { LiveShot } from '@/components/machine/live-shot';
import { ScaleStatus } from '@/components/machine/scale-status';
import { TabPage } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { Column } from '@/components/ui/column';
import { LinkRow, Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { useSession } from '@/context/machine';
import { useLargeText } from '@/hooks/use-large-text';
import { activitiesFor } from '@/lib/activities';
import { cleaningDue } from '@/lib/cleaning';
import { doseName } from '@/lib/doses';
import { currentFaults } from '@/lib/faults';
import { recordedSeconds } from '@/lib/pulls';
import { placeScales, scaleReading } from '@/lib/scales';
import { weightsOf } from '@/lib/shots';

export default function Dashboard() {
  const session = useSession();
  const { snapshot, balance, check, reconnecting, pulls, live, finishedShots, closeFinishedShot, shots, settings } = session;
  const targetWeights = settings?.doseState === 'loaded' && settings.mode === 1 ? settings.targets : undefined;
  const largeText = useLargeText();
  if (!snapshot) return null;
  const { groups, tea, filling, meters } = snapshot;
  const activities = activitiesFor(snapshot);
  const twoGroups = hasTwoGroups(snapshot);
  const status = reconnecting ? 'Reconnecting…' : activities.join(' · ') || 'Idle';
  const activityTone = activities.length > 0 ? 'live' : 'muted';
  const lastShots = finishedShots.filter(({ closed, curve }) => !closed && weightsOf(curve).length > 0);
  const faults = reconnecting ? [] : currentFaults({ snapshot, settings, balance, active: check.faults });
  const due = cleaningDue(snapshot, check.counters);
  const paired = !!settings?.scale;
  const scales = placeScales(balance?.groups ?? [], {
    mode: balance?.mode ?? 0, twoGroups, separate: paired ? check.assignments && !!check.assignments.secondary : false,
  });
  const reading = (scale?: (typeof scales)['shared']) => scale && scaleReading({ ...scale, monitorLost: balance?.monitorLost }, paired);
  const sharedScale = reading(scales.shared);
  return (
    <TabPage title="Machine">
      <Text accessibilityLiveRegion="polite" className="font-medium">
        <Text tone={reconnecting ? 'error' : activityTone}>● </Text>
        {status}
      </Text>
      {faults.length > 0 && (
        <Card accessibilityLiveRegion="polite" className="gap-2">
          <Text tone="error" variant="headline">Machine warnings</Text>
          <Column spacing="small">
            {faults.map((fault) => <Text key={fault} selectable variant="detail">{fault}</Text>)}
          </Column>
        </Card>
      )}
      {due.length > 0 && (
        <Card className="py-2">
          <LinkRow detail={due.join('\n')} href="/settings/cleaning" label="Cleaning due" tone="error" withAnchor />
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
          const programming = snapshot.programming === `Group ${number}`;
          return (
            <GroupCard key={number} button={g.settling && g.button === 'None' ? buttons[shot?.button ?? -1] ?? 'None' : g.button}
              group={g}
              // Outside Brew by weight, a group only weighs for Program by weight.
              learning={programming || (balance?.mode !== 1 && !!balance && balance.groups[i].phase !== 'idle')}
              meters={meters} number={number} programming={programming} pull={showTime ? pull : undefined}
              recorded={pull && !running ? recordedSeconds(pull, number, finishedShots, shots) : undefined}
              scale={reading(scales.groups[i])} settings={settings} twoGroups={twoGroups} />
          );
        })}
      </View>
      {sharedScale && <Card><ScaleStatus {...sharedScale} /></Card>}
      <Card className="py-2.5">
        <Rows>
          <Row label="Boiler" tone={filling ? 'accent' : 'muted'} value={filling ? 'Filling' : 'Idle'} />
          <Row label="Hot water" tone={tea ? 'accent' : 'muted'} value={tea ? 'Dispensing' : 'Idle'} />
        </Rows>
      </Card>
      {live.map((shot) => (
        <LiveShot key={shot.group} name={doseName(settings, shot.button)} shot={shot}
          targetWeight={(targetWeights?.[shot.button] ?? 0) / 10} twoGroups={twoGroups} />
      ))}
      {lastShots.map((shot) => (
        <FinishedShot key={shot.key} close={closeFinishedShot} name={doseName(settings, shot.button)}
          record={shots.find(({ key }) => key === shot.key)} shot={shot} targetWeight={targetWeights?.[shot.button] ?? 0}
          twoGroups={twoGroups} />
      ))}
    </TabPage>
  );
}
