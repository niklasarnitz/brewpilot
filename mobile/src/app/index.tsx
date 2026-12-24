import { use } from 'react';
import { ScrollView, useWindowDimensions, View } from 'react-native';
import type { MachineSettings } from '@/ble/machine-settings';
import { buttons, type Snapshot } from '@/ble/protocol';
import { FinishedShot } from '@/components/machine/finished-shot';
import { LiveShot } from '@/components/machine/live-shot';
import { Panel } from '@/components/machine/panel';
import { PullTime } from '@/components/machine/pull-time';
import { ScaleCard } from '@/components/machine/scale-card';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { activitiesFor } from '@/lib/activities';
import { pulseCount } from '@/lib/shot-format';

type Group = Snapshot['groups'][number];

function groupStatus(group: Group, cycles?: number) {
  if (group.cycle) return cycles === undefined ? `Wash ${group.cycle}` : `Wash ${group.cycle}/${cycles}`;
  if (group.extracting) return 'Extracting';
  if (group.settling) return 'Settling';
  return group.taring ? 'Taring' : 'Idle';
}

function groupDetail(group: Group, names?: readonly string[]) {
  if (group.cycle) return group.extracting ? 'Flushing' : 'Paused';
  if (group.button === 'None') return 'No dose';
  return names?.[buttons.indexOf(group.button)] || group.button;
}

function machineWarnings({ boilerFillWarning, groups }: Snapshot, doseState?: MachineSettings['doseState']) {
  const warnings: string[] = [];
  if (boilerFillWarning)
    warnings.push('The boiler has been filling for 2 minutes. Check the water supply.');
  if (doseState === 'unreadable')
    warnings.push('Dose settings are unreadable. Continuous still works. Open Settings to replace the dose settings.');
  if (doseState === 'unavailable')
    warnings.push('Dose settings are temporarily unavailable. Continuous still works. Wait for the machine to recover.');
  if (groups.some((g) => g.cycle) && groups.some((g) => g.extracting && !g.cycle))
    warnings.push('Cleaning and brewing are active at the same time.');
  groups.forEach((group, i) => {
    if (group.noFlow)
      warnings.push(`Group ${i + 1}: No flow detected for 15 seconds. Check the shot or press STOP on the machine.`);
  });
  return warnings;
}

export default function Dashboard() {
  const session = use(MachineContext)!;
  const { snapshot, balance, reconnecting, pulls, live, finishedShots, closeFinishedShot, shots, settings } = session;
  const names = settings?.doseState === 'loaded' ? settings.names.map((name) => name.trim()) : undefined;
  const targetWeights = settings?.doseState === 'loaded' && settings.mode === 1 ? settings.targets : undefined;
  const { fontScale } = useWindowDimensions();
  const state = snapshot!;
  const { groups, tea, filling, programming, pump, meters, uptime } = state;
  const activities = activitiesFor(state);
  const dual = groups.every((g) => g.enabled);
  const rows = [
    ['Pump', pump ? 'Running' : 'Off', pump],
    ['Boiler fill', filling ? 'Filling' : 'Idle', filling],
    ['Hot water', tea ? 'Dispensing' : 'Idle', tea],
    ['Programming', programming, programming !== 'Off'],
  ] as const;
  const status = reconnecting ? 'Reconnecting…' : activities.join(' · ') || 'Idle';
  const activityTone = activities.length ? 'live' : 'muted';
  const warnings = machineWarnings(state, settings?.doseState);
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
          Up {Math.floor(uptime / 3600)}h {Math.floor(uptime / 60) % 60}m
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
      <View className={fontScale > 1.3 ? 'gap-3' : 'flex-row gap-3'}>
        {groups.map((g, i) => {
          const running = g.extracting && !g.cycle;
          const pull = pulls[i] ?? (running ? live.find(({ group }) => group === i + 1) : undefined);
          const showTime = !!pull && !(running && reconnecting);
          return (
            g.enabled && (
              <Card key={i} className="flex-1 gap-1.5">
                <Text variant="detail" tone="muted">
                  Group {i + 1}
                </Text>
                <Panel group={g} dual={dual} />
                {/* One line, so that the label cannot push the time below it. */}
                <View className="flex-row items-end gap-2">
                  <Text variant="headline" tone={g.extracting ? 'accent' : 'text'} numberOfLines={1} className="flex-1">
                    {groupStatus(g, settings?.cleaningState === 'ready' ? settings.cleaning.cycles : undefined)}
                  </Text>
                  {showTime && !running && <Text variant="detail" tone="muted">Last shot</Text>}
                </View>
                <View className="min-h-6 flex-row items-start gap-2">
                  <Text variant="detail" tone="muted" className="flex-1 pt-0.5">
                    {groupDetail(g, names)}
                  </Text>
                  {showTime && <PullTime key={pull.start} pull={pull} />}
                </View>
                {meters && g.extracting && !g.cycle && (
                  <>
                    <Text variant="detail">{pulseCount(g.pulses, g.target)}</Text>
                    {!!g.target && (
                      <View className="h-1.5 overflow-hidden rounded-full bg-line">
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
        <LiveShot key={shot.group} shot={shot} doseName={names?.[shot.button]}
          targetWeight={(targetWeights?.[shot.button] ?? 0) / 10} />
      ))}
      {finishedShots.map((shot) => (
        <FinishedShot key={shot.key} shot={shot} record={shots.find(({ key }) => key === shot.key)}
          doseName={names?.[shot.button]} targetWeight={(targetWeights?.[shot.button] ?? 0) / 10} close={closeFinishedShot} />
      ))}
      {balance && <ScaleCard balance={balance} />}
      <Card className="py-0.5">
        {rows.map(([label, value, on], i) => (
          <View
            key={label}
            className={`min-h-14 flex-row items-center gap-3 border-line ios:min-h-12 ${i ? 'ios:border-t-hairline' : ''}`}
          >
            <Text className="flex-1">{label}</Text>
            <Text tone={on ? 'accent' : 'muted'}>{value}</Text>
          </View>
        ))}
      </Card>
    </ScrollView>
  );
}
