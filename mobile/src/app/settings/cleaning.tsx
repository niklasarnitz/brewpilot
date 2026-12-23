import { use, useCallback, useState } from 'react';
import { View } from 'react-native';
import { type Cleaning as CleaningValues, type MachineCommands, parseUnsigned } from '@/ble/machine-settings';
import { CommandPage, type CommandForm, NumberField } from '@/components/machine/command-page';
import { confirmChange } from '@/lib/confirm-change';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';

async function load(commands: MachineCommands) {
  const settings = await commands.settings();
  const counts = await commands.counters().catch(() => undefined);
  return { settings, counts };
}

type CleaningData = Awaited<ReturnType<typeof load>>;

export default function Cleaning() {
  return <CommandPage load={load} content={CleaningContent} />;
}

function CleaningContent(form: CommandForm<CleaningData>) {
  const { cleaningState, cleaning } = form.data.settings;
  if (cleaningState === 'unavailable')
    return (
      <>
        <Text accessibilityRole="alert" tone="error">Cleaning settings are temporarily unavailable. Wait until the machine is idle, then refresh.</Text>
        <Card className="gap-3">
          <Text variant="headline">Cleaning reminder</Text>
          <SinceBackflush {...form} />
        </Card>
      </>
    );
  return <CleaningForm key={JSON.stringify([cleaningState, cleaning])} {...form} />;
}

function SinceBackflush({ data: { counts }, blocked, run }: CommandForm<CleaningData>) {
  const { snapshot } = use(MachineContext)!;
  const active = snapshot?.groups.flatMap((group, i) => group.enabled ? [i + 1] : []) ?? [];
  if (!counts) return <Text variant="detail" tone="error">Could not read the extractions since the last backflush. Try refreshing.</Text>;
  const single = active.length === 1;
  return (
    <>
      {!counts.reliable && <Text accessibilityRole="alert" tone="error">Stored counters are unavailable or not yet saved. Displayed counts may be incomplete.</Text>}
      {active.length > 1 && <Text variant="detail" tone="muted">Since last backflush</Text>}
      {active.map((group) => (
        <GroupCount key={group} group={group} single={single} blocked={blocked} run={run}
          count={counts.sinceCleaning[group - 1]} due={counts.reminders[group - 1]} />
      ))}
    </>
  );
}

function GroupCount({ group, single, count, due, blocked, run }: Readonly<{
  group: number; single: boolean; count: bigint; due: boolean;
}> & Pick<CommandForm<CleaningData>, 'blocked' | 'run'>) {
  const target = single ? 'cleaning count' : `group ${group} cleaning count`;
  const tone = due ? 'error' : 'text';
  const reset = useCallback(() => {
    confirmChange(`Reset ${target}?`, 'Usage counters stay unchanged. The reset saves when the machine is idle.', 'Reset',
      () => run((commands) => commands.reset({ scope: 'cleaning', group })));
  }, [group, run, target]);
  return (
    <View className="gap-1">
      <View className="flex-row items-center justify-between gap-3">
        <Text className="flex-1" tone={tone}>{single ? 'Since last backflush' : `Group ${group}`}{due ? ' · Cleaning due' : ''}</Text>
        <Text className="tabular-nums" tone={tone}>{count.toString()}</Text>
      </View>
      <Action label={`Reset ${target}`} off={blocked} run={reset} />
    </View>
  );
}

function CleaningForm(form: CommandForm<CleaningData>) {
  const { data: { settings: { cleaning, cleaningState } }, blocked, run } = form;
  const repair = cleaningState === 'unreadable';
  const [pump, setPump] = useState(String(cleaning.pumpMs));
  const [pause, setPause] = useState(String(cleaning.pauseMs));
  const [cycle, setCycle] = useState(String(cleaning.cycles));
  const [interval, setInterval] = useState(String(cleaning.reminderEvery));
  const pumpMs = parseUnsigned(pump, 1), pauseMs = parseUnsigned(pause);
  const cycles = parseUnsigned(cycle, 1, 255), reminderEvery = parseUnsigned(interval);
  const valid = pumpMs !== undefined && pauseMs !== undefined && cycles !== undefined && reminderEvery !== undefined;
  const changed = pumpMs !== cleaning.pumpMs || pauseMs !== cleaning.pauseMs || cycles !== cleaning.cycles || reminderEvery !== cleaning.reminderEvery;

  function save() {
    if (!valid) return;
    const values = { pumpMs, pauseMs, cycles, reminderEvery };
    if (repair) {
      confirmChange('Replace cleaning settings?', 'This replaces all four stored settings with the values shown.',
        'Replace settings', () => run((commands) => commands.repairCleaning(values)));
      return;
    }
    const edit: Partial<CleaningValues> = {};
    for (const key of Object.keys(values) as (keyof CleaningValues)[])
      if (values[key] !== cleaning[key]) edit[key] = values[key];
    run((commands) => commands.setCleaning(edit));
  }

  return (
    <>
      {repair && <Text accessibilityRole="alert" tone="error">Stored cleaning settings are unreadable. Review all four values below before replacing the record.</Text>}
      <Card className="gap-3">
        <Text variant="headline">Backflush program</Text>
        <Text variant="detail" tone="muted">These timings apply to both groups. Start and stop backflushing on the machine.</Text>
        <NumberField label="Pump time (ms)" initial={pump} onChange={setPump} blocked={blocked} />
        <NumberField label="Pause time (ms)" initial={pause} onChange={setPause} blocked={blocked} />
        <NumberField label="Wash cycles" initial={cycle} onChange={setCycle} blocked={blocked} />
      </Card>
      <Card className="gap-3">
        <Text variant="headline">Cleaning reminder</Text>
        <NumberField label="Extractions per group" initial={interval} onChange={setInterval} blocked={blocked} />
        <SinceBackflush {...form} />
        <Text variant="detail" tone="muted">Only extractions of at least five seconds count. Enter 0 to disable the reminder.</Text>
      </Card>
      {!valid && <Text tone="error">Enter whole numbers, a positive pump time, and 1 to 255 cycles.</Text>}
      <Action primary label={repair ? 'Replace cleaning settings' : 'Save cleaning settings'}
        off={blocked || !valid || (!repair && !changed)} run={save} />
    </>
  );
}
