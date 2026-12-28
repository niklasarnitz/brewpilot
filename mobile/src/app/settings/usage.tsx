import { use, useState } from 'react';
import { type CounterReset, groupCounters, machineCounters, timeCounters, type MachineCommands } from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { KeySymbol } from '@/components/dose-name';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { Choice } from '@/components/ui/choice';
import { Notice } from '@/components/ui/notice';
import { Row, Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { MachineContext } from '@/context/machine';
import { doseName, spokenDose } from '@/lib/doses';
import { formatCount, formatDuration } from '@/lib/format';

async function load(commands: MachineCommands) {
  const counts = await commands.counters();
  const settings = await commands.settings().catch(() => undefined);
  return { counts, settings };
}

type UsageData = Awaited<ReturnType<typeof load>>;

export default function Usage() {
  return <CommandPage load={load} content={Counters} />;
}

function Counters({ blocked, data: { counts, settings }, run }: CommandForm<UsageData>) {
  const { snapshot } = use(MachineContext)!;
  const active = snapshot?.groups.flatMap((group, i) => group.enabled ? [i + 1] : []) ?? [];
  const twoGroups = hasTwoGroups(snapshot);
  const areas = ['Machine', ...active.map((group) => twoGroups ? `Group ${group}` : 'Group')];
  const [area, setArea] = useState(0);
  const [counter, setCounter] = useState(0);
  const group = active[area - 1];
  const ids = group ? groupCounters : machineCounters;
  // The first four of a group count its dose keys, the fifth Continuous.
  const labels = ids.map((id, i) => group && i < 4 ? doseName(settings, i) : id);
  const values = group ? counts.groups[group - 1] : counts.machine;
  // The picker shows no key symbol, and two keys can have the same name.
  const options = ids.map((id, i) => labels[i] === id ? id : `${labels[i]} (${id})`);
  const selected = options[counter];

  const reset = (target: CounterReset, label: string, impact: string) => ({
    waiting: 'Resetting…',
    off: blocked,
    confirm: { title: `Reset ${label}?`, message: `${impact} The reset saves when the machine is idle.`, label: 'Reset' },
    write: () => run((commands) => commands.reset(target)),
  });

  return (
    <>
      {!counts.reliable && <Notice message="Stored counters are unavailable or not yet saved. Displayed counts may be incomplete." />}
      {counts.concurrent && <Notice message="Cleaning and brewing are active at the same time." />}
      <Card className="gap-3">
        <Text variant="headline">Usage counters</Text>
        <Choice label="Show counters for" options={areas} value={area} onChange={(value) => { setArea(value); setCounter(0); }} />
        <Rows>
          {ids.map((id, index) => (
            <Row key={`${group ?? 0}:${id}`} label={labels[index]}
              icon={group && index < 5 ? <KeySymbol button={index} /> : undefined}
              spoken={group && index < 5 ? spokenDose(labels[index], index) : undefined}
              value={timeCounters.includes(id) ? formatDuration(Number(values[index] / 1000n)) : formatCount(values[index])} />
          ))}
        </Rows>
        <Choice label="Counter to reset" options={options} value={counter} onChange={setCounter} blocked={blocked} />
        <WriteAction destructive label="Reset selected counter"
          {...reset(group ? { scope: 'groupCounter', group, counter } : { scope: 'machineCounter', counter },
            group && !twoGroups ? selected : `${areas[area]}: ${selected}`, 'No other counter changes.')} />
        {!!group && <WriteAction destructive label={`Reset ${areas[area].toLowerCase()} usage`}
          {...reset({ scope: 'group', group }, `${areas[area].toLowerCase()} usage`,
            `The cleaning count${twoGroups ? ', other group,' : ''} and machine totals stay unchanged.`)} />}
      </Card>
      <WriteAction destructive label="Reset all usage"
        {...reset({ scope: 'usage' }, 'all usage counters', 'This clears machine and group usage counters. Cleaning counts stay unchanged.')} />
    </>
  );
}
