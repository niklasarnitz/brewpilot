import { use } from 'react';
import { ScrollView, useWindowDimensions, View } from 'react-native';
import { compatibility, type Snapshot } from '@/ble/protocol';
import { LiveShot } from '@/components/machine/live-shot';
import { Panel } from '@/components/machine/panel';
import { ScaleCard } from '@/components/machine/scale-card';
import { TabHeader } from '@/components/machine/tab-header';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { activitiesFor } from '@/lib/activities';
import { pulseCount } from '@/lib/shot-format';

type Group = Snapshot['groups'][number];

function groupStatus(group: Group, cycles?: number) {
  if (group.cycle) {
    const total = cycles === undefined ? '' : `/${cycles}`;
    return `Wash ${group.cycle}${total}`;
  }
  if (group.extracting) return 'Extracting';
  if (group.settling) return 'Settling';
  return group.taring ? 'Taring' : 'Idle';
}

function groupDetail(group: Group) {
  if (group.cycle) return group.extracting ? 'Flushing' : 'Paused';
  return group.button === 'None' ? 'No dose' : group.button;
}

export default function Dashboard() {
  const { snapshot, wash, balance, reconnecting, live, board, transport, available } = use(MachineContext)!;
  const { fontScale } = useWindowDimensions();
  const state = snapshot!;
  const { groups, tea, filling, programming, pump, meters, uptime } = state;
  const appOutdated = !!board && compatibility(board.protocol) === 'app-older';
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
  const warnings: string[] = [];
  if (state.boilerFillWarning)
    warnings.push('The boiler has been filling for 2 minutes. Check the water supply.');
  groups.forEach((group, i) => {
    if (group.noFlow)
      warnings.push(`Group ${i + 1}: No flow detected for 15 seconds. Check the shot or press STOP on the machine.`);
  });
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
      {transport && (
        <Text accessibilityLiveRegion="polite" variant="detail" tone="muted">
          {transport === 'lan' ? 'Wi-Fi active' : 'Bluetooth active'}
          {available.length > 1 ? ` · ${transport === 'lan' ? 'Bluetooth' : 'Wi-Fi'} available` : ''}
        </Text>
      )}
      {appOutdated && (
        <Card className="gap-2">
          <Text variant="headline">Update the app</Text>
          <Text variant="detail" tone="muted">
            This machine speaks a newer version of the BrewPilot protocol than this app. Settings
            stay off until you update the app.
          </Text>
        </Card>
      )}
      {!reconnecting && warnings.length > 0 && (
        <Card className="gap-2" accessibilityLiveRegion="polite">
          <Text variant="headline" tone="error">Machine warnings</Text>
          {warnings.map((warning) => (
            <Text key={warning} variant="detail" selectable>{warning}</Text>
          ))}
        </Card>
      )}
      {live.map((shot) => (
        <LiveShot key={shot.group} shot={shot} meters={meters} />
      ))}
      <View className={fontScale > 1.3 ? 'gap-3' : 'flex-row gap-3'}>
        {groups.map(
          (g, i) =>
            g.enabled && (
              <Card key={i} className="flex-1 gap-1.5">
                <Text variant="detail" tone="muted">
                  Group {i + 1}
                </Text>
                <Panel group={g} dual={dual} />
                <Text variant="headline" tone={g.extracting ? 'accent' : 'text'}>
                  {groupStatus(g, wash?.count)}
                </Text>
                <Text variant="detail" tone="muted">
                  {groupDetail(g)}
                </Text>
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
            ),
        )}
      </View>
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
