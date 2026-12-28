import { use } from 'react';
import { ScrollView, View } from 'react-native';
import type { MachineSettings } from '@/ble/machine-settings';
import { buttons, hasTwoGroups, type Snapshot } from '@/ble/protocol';
import { FinishedShot } from '@/components/machine/finished-shot';
import { LiveShot } from '@/components/machine/live-shot';
import { Panel } from '@/components/machine/panel';
import { PullTime } from '@/components/machine/pull-time';
import { ScaleCard } from '@/components/machine/scale-card';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLargeText } from '@/hooks/use-large-text';
import { activitiesFor, programmingTarget } from '@/lib/activities';
import { doseName } from '@/lib/doses';
import { formatDuration } from '@/lib/format';
import { recordedSeconds } from '@/lib/pulls';
import { pulseCount } from '@/lib/shot-format';
import { weightsOf } from '@/lib/shots';

type Group = Snapshot['groups'][number];

function groupStatus(group: Group, cycles?: number) {
  if (group.cycle) return cycles === undefined ? `Wash ${group.cycle}` : `Wash ${group.cycle}/${cycles}`;
  if (group.extracting) return 'Extracting';
  if (group.settling) return 'Settling';
  return group.taring ? 'Taring' : 'Idle';
}

function groupDetail(group: Group, settings?: MachineSettings) {
  if (group.cycle) return group.extracting ? 'Flushing' : 'Paused';
  if (group.button === 'None') return 'No dose';
  return doseName(settings, buttons.indexOf(group.button));
}

function machineWarnings({ boilerFillWarning, groups }: Snapshot, twoGroups: boolean, doseState?: MachineSettings['doseState']) {
  const warnings: string[] = [];
  if (boilerFillWarning)
    warnings.push('The boiler has been filling for 2 minutes. Check the water supply.');
  if (doseState === 'unavailable')
    warnings.push('Dose settings are temporarily unavailable. Continuous still works. Wait for the machine to recover.');
  if (groups.some((g) => g.cycle) && groups.some((g) => g.extracting && !g.cycle))
    warnings.push('Cleaning and brewing are active at the same time.');
  groups.forEach((group, i) => {
    if (group.noFlow)
      warnings.push(`${twoGroups ? `Group ${i + 1}: ` : ''}No flow detected for 15 seconds. Check the shot or press STOP on the machine.`);
  });
  return warnings;
}

export default function Dashboard() {
  const session = use(MachineContext)!;
  const { snapshot, balance, reconnecting, pulls, live, finishedShots, closeFinishedShot, shots, settings } = session;
  const targetWeights = settings?.doseState === 'loaded' && settings.mode === 1 ? settings.targets : undefined;
  const largeText = useLargeText();
  const state = snapshot!;
  const { groups, tea, filling, pump, meters, uptime } = state;
  const activities = activitiesFor(state);
  const twoGroups = hasTwoGroups(state);
  const programming = programmingTarget(state);
  const rows = [
    ['Pump', pump ? 'Running' : 'Off', pump],
    ['Boiler fill', filling ? 'Filling' : 'Idle', filling],
    ['Hot water', tea ? 'Dispensing' : 'Idle', tea],
    ['Programming', programming, programming !== 'Off'],
  ] as const;
  const status = reconnecting ? 'Reconnecting…' : activities.join(' · ') || 'Idle';
  const activityTone = activities.length ? 'live' : 'muted';
  const lastShots = finishedShots.filter(({ closed, curve }) => !closed && weightsOf(curve).length > 0);
  const warnings = machineWarnings(state, twoGroups, settings?.doseState);
  return (
    <ScrollView
      className="bg-page"
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 pb-5 ios:px-5"
    >
      <TabHeader title="Machine" />
      <View className="flex-row flex-wrap items-center justify-between gap-2">
        <Text accessibilityLiveRegion="polite" className="font-medium">
          <Text tone={reconnecting ? 'error' : activityTone}>● </Text>
          {status}
        </Text>
        <Text variant="detail" tone="muted">
          Up {formatDuration(uptime)}
        </Text>
      </View>
      {!reconnecting && warnings.length > 0 && (
        <Card className="gap-2" accessibilityLiveRegion="polite">
          <Text variant="headline" tone="error">Machine warnings</Text>
          {warnings.map((warning) => (
            <Text key={warning} variant="detail" selectable>{warning}</Text>
          ))}
        </Card>
      )}
      <View className={largeText ? 'gap-3' : 'flex-row gap-3'}>
        {groups.map((g, i) => {
          const running = g.extracting && !g.cycle;
          const pull = pulls[i] ?? (running ? live.find(({ group }) => group === i + 1) : undefined);
          const showTime = !!pull && (running ? !reconnecting : !lastShots.some(({ group }) => group === i + 1));
          return (
            g.enabled && (
              <Card key={i} className="flex-1 gap-1.5">
                {twoGroups && <Text variant="detail" tone="muted">Group {i + 1}</Text>}
                <Panel group={g} dual={twoGroups} />
                {/* One line, so that the label cannot push the time below it. */}
                <View className="flex-row items-end gap-2">
                  <Text variant="headline" tone={g.extracting ? 'accent' : 'text'} numberOfLines={1} className="flex-1">
                    {groupStatus(g, settings?.cleaningState === 'ready' ? settings.cleaning.cycles : undefined)}
                  </Text>
                  {showTime && !running && <Text variant="detail" tone="muted">Last shot</Text>}
                </View>
                <View className="min-h-6 flex-row items-start gap-2">
                  <Text variant="detail" tone="muted" className="flex-1 pt-0.5">
                    {groupDetail(g, settings)}
                  </Text>
                  {showTime && (
                    <PullTime key={pull.start} pull={pull}
                      recorded={running ? undefined : recordedSeconds(pull, i + 1, finishedShots, shots)} />
                  )}
                </View>
                {meters && g.extracting && !g.cycle && (
                  <>
                    <Text variant="detail">{pulseCount(g.pulses, g.target)}</Text>
                    {!!g.target && (
                      <View className="h-2 overflow-hidden rounded-full bg-line">
                        <View
                          className="h-full rounded-full bg-accent"
                          // eslint-disable-next-line no-restricted-syntax -- Live progress has no class.
                          style={{ width: `${Math.min(100, (100 * g.pulses) / g.target)}%` }}
                        />
                      </View>
                    )}
                  </>
                )}
              </Card>
            )
          );
        })}
      </View>
      {live.map((shot) => (
        <LiveShot key={shot.group} shot={shot} name={doseName(settings, shot.button)} twoGroups={twoGroups}
          targetWeight={(targetWeights?.[shot.button] ?? 0) / 10} />
      ))}
      {lastShots.map((shot) => (
        <FinishedShot key={shot.key} shot={shot} record={shots.find(({ key }) => key === shot.key)}
          name={doseName(settings, shot.button)} twoGroups={twoGroups} targetWeight={targetWeights?.[shot.button] ?? 0} close={closeFinishedShot} />
      ))}
      {balance && <ScaleCard balance={balance} twoGroups={twoGroups} />}
      <Card className="py-0.5">
        <Rows>
          {rows.map(([label, value, on]) => (
            <Row key={label} label={label} value={value} tone={on ? 'accent' : 'muted'} />
          ))}
        </Rows>
      </Card>
    </ScrollView>
  );
}
