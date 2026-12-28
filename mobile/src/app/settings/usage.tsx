import { use, useCallback, useState } from 'react';
import { groupCounters, machineCounters, timeCounters, type MachineCommands } from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { KeySymbol } from '@/components/dose-name';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { Choice } from '@/components/ui/choice';
import { Notice } from '@/components/ui/notice';
import { Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { WriteAction, WriteRow } from '@/components/ui/write-action';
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
  const group = active[area - 1];
  const ids = group ? groupCounters : machineCounters;
  // The first four of a group count its dose keys, the fifth Continuous.
  const labels = ids.map((id, i) => group && i < 4 ? doseName(settings, i) : id);
  const values = group ? counts.groups[group - 1] : counts.machine;
  // The question shows no key symbol, and two keys can have the same name.
  const names = ids.map((id, i) => labels[i] === id ? id : `${labels[i]} (${id})`);

  return (
    <>
      {!counts.reliable && <Notice message="Stored counters are unavailable or not yet saved. Displayed counts may be incomplete." />}
      {counts.concurrent && <Notice message="Cleaning and brewing are active at the same time." />}
      <Card className="gap-3">
        <Text variant="headline">Usage counters</Text>
        <Choice label="Show counters for" options={areas} value={area} onChange={setArea} />
        <Text variant="detail" tone="muted">Tap a counter to reset it.</Text>
        <Rows>
          {ids.map((id, index) => (
            <Counter key={`${group ?? 0}:${id}`} group={group} index={index} label={labels[index]}
              name={group && !twoGroups ? names[index] : `${areas[area]}: ${names[index]}`}
              value={timeCounters.includes(id) ? formatDuration(Number(values[index] / 1000n)) : formatCount(values[index])}
              blocked={blocked} run={run} />
          ))}
        </Rows>
        {!!group && (
          <ResetUsage group={group} label={`Reset ${areas[area].toLowerCase()} usage`}
            confirm={question(`${areas[area].toLowerCase()} usage`,
              `The cleaning count${twoGroups ? ', other group,' : ''} and machine totals stay unchanged.`)}
            blocked={blocked} run={run} />
        )}
      </Card>
      <ResetUsage label="Reset all usage" blocked={blocked} run={run}
        confirm={question('all usage counters', 'This clears machine and group usage counters. Cleaning counts stay unchanged.')} />
    </>
  );
}

const question = (label: string, impact: string) => ({
  title: `Reset ${label}?`, message: `${impact} The reset saves when the machine is idle.`, label: 'Reset',
});

type ResetProps = Pick<CommandForm<UsageData>, 'blocked' | 'run'> & Readonly<{ group?: number; label: string }>;

// Of a group, or of the machine without one.
function Counter({ group, index, label, name, value, blocked, run }: ResetProps & Readonly<{ index: number; name: string; value: string }>) {
  const reset = useCallback(() => run((commands) => commands.reset(
    group ? { scope: 'groupCounter', group, counter: index } : { scope: 'machineCounter', counter: index },
  )), [group, index, run]);
  const key = !!group && index < 5;
  return (
    <WriteRow label={label} value={value} icon={key ? <KeySymbol button={index} /> : undefined}
      spoken={key ? spokenDose(label, index) : undefined} hint="Resets this counter after a confirmation"
      waiting="Resetting…" off={blocked} confirm={question(name, 'No other counter changes.')} write={reset} />
  );
}

// Of a group, or everything without one.
function ResetUsage({ group, label, confirm, blocked, run }: ResetProps & Readonly<{ confirm: ReturnType<typeof question> }>) {
  const reset = useCallback(() => run((commands) => commands.reset(group ? { scope: 'group', group } : { scope: 'usage' })), [group, run]);
  return <WriteAction destructive label={label} waiting="Resetting…" off={blocked} confirm={confirm} write={reset} />;
}
