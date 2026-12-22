import { use, useState } from 'react';
import { View } from 'react-native';
import { type CounterReset, groupCounters, machineCounters, type MachineCommands } from '@/ble/machine-settings';
import { Choice, CommandPage, type CommandForm } from '@/components/machine/command-page';
import { confirmChange } from '@/lib/confirm-change';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';

async function load(commands: MachineCommands) {
  const counts = await commands.counters();
  const settings = await commands.settings().catch(() => undefined);
  return { counts, settings };
}

type Maintenance = Awaited<ReturnType<typeof load>>;

export default function MaintenanceScreen() {
  return <CommandPage load={load} content={Counters} />;
}

function Counters({ blocked, data: { counts, settings }, run }: CommandForm<Maintenance>) {
  const { snapshot } = use(MachineContext)!;
  const active = snapshot?.groups.flatMap((group, i) => group.enabled ? [i + 1] : []) ?? [];
  const areas = ['Machine', ...active.map((group) => `Group ${group}`)];
  const [area, setArea] = useState(0);
  const [counter, setCounter] = useState(0);
  const group = active[area - 1];
  const names = group && settings?.doseState === 'loaded' ? settings.names : undefined;
  const ids = group ? groupCounters : machineCounters;
  const labels = ids.map((name, i) => names?.[i]?.trim() || name);
  const values = group ? counts.groups[group - 1] : counts.machine;
  const options = labels.map((label, i) => `${i + 1}. ${label}`);
  const selected = options[counter];

  function reset(target: CounterReset, label: string, impact: string) {
    confirmChange(`Reset ${label}?`, `${impact} The reset saves when the machine is idle.`, 'Reset',
      () => run((commands) => commands.reset(target)));
  }

  return (
    <>
      {!counts.reliable && <Text accessibilityRole="alert" tone="error">Stored counters are unavailable or not yet saved. Displayed counts may be incomplete.</Text>}
      {counts.concurrent && <Text accessibilityRole="alert" tone="error">Cleaning and brewing are active at the same time.</Text>}
      <Card className="gap-3">
        <Text variant="headline">Cleaning status</Text>
        {active.map((groupNumber) => {
          const interval = settings?.cleaningState === 'ready' ? settings.cleaning.reminderEvery : undefined;
          const due = counts.reminders[groupNumber - 1];
          return (
            <View key={groupNumber} className="gap-1">
              <Text tone={due ? 'error' : 'text'}>Group {groupNumber}{due ? ' · Cleaning due' : ''}</Text>
              <Text variant="detail" tone="muted">
                {counts.sinceCleaning[groupNumber - 1].toString()} extractions since cleaning{interval ? ` / ${interval}` : ''}
                {interval === 0 ? ' · Reminder off' : ''}
              </Text>
              <Action label={`Reset group ${groupNumber} cleaning count`} off={blocked}
                run={() => reset({ scope: 'cleaning', group: groupNumber }, `group ${groupNumber} cleaning count`, 'Usage counters stay unchanged.')} />
            </View>
          );
        })}
      </Card>
      <Card className="gap-3">
        <Text variant="headline">Usage counters</Text>
        <Choice label="Show counters for" options={areas} value={area} onChange={(value) => { setArea(value); setCounter(0); }} />
        {ids.map((id, index) => (
          <View key={`${group ?? 0}:${id}`} className="flex-row items-start justify-between gap-3">
            <Text className="flex-1" variant="detail" tone="muted">{labels[index]}</Text>
            <Text variant="detail" selectable>{values[index].toString()}</Text>
          </View>
        ))}
        <Choice label="Counter to reset" options={options} value={counter} onChange={setCounter} blocked={blocked} />
        <Action label="Reset selected counter" off={blocked}
          run={() => reset(group ? { scope: 'groupCounter', group, counter } : { scope: 'machineCounter', counter },
            `${areas[area]}: ${selected}`, 'No other counter changes.')} />
        {!!group && <Action label={`Reset group ${group} usage`} off={blocked}
          run={() => reset({ scope: 'group', group }, `group ${group} usage`, 'The cleaning count, other group, and machine totals stay unchanged.')} />}
      </Card>
      <Action label="Reset all usage" off={blocked}
        run={() => reset({ scope: 'usage' }, 'all usage counters', 'This clears machine and group usage counters. Cleaning counts stay unchanged.')} />
    </>
  );
}
