import { use, useCallback, useState } from 'react';
import { View } from 'react-native';
import { type Cleaning as CleaningValues, type MachineCommands, parseUnsigned } from '@/ble/machine-settings';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { confirmChange } from '@/lib/confirm-change';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { NumberField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { Row } from '@/components/ui/row';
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
        <Notice message="Cleaning settings are temporarily unavailable. Wait until the machine is idle, then refresh." />
        <Card className="gap-3">
          <Text variant="headline">Cleaning reminder</Text>
          <SinceBackflush {...form} />
        </Card>
      </>
    );
  return <CleaningForm key={JSON.stringify(cleaning)} {...form} />;
}

function SinceBackflush({ data: { counts }, blocked, run }: CommandForm<CleaningData>) {
  const { snapshot } = use(MachineContext)!;
  const active = snapshot?.groups.flatMap((group, i) => group.enabled ? [i + 1] : []) ?? [];
  if (!counts) return <Notice message="Could not read the extractions since the last backflush. Try refreshing." />;
  const single = active.length === 1;
  return (
    <>
      {!counts.reliable && <Notice message="Stored counters are unavailable or not yet saved. Displayed counts may be incomplete." />}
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
  const reset = useCallback(() => {
    confirmChange(`Reset ${target}?`, 'Usage counters stay unchanged. The reset saves when the machine is idle.', 'Reset',
      () => run((commands) => commands.reset({ scope: 'cleaning', group })));
  }, [group, run, target]);
  return (
    <View className="gap-1">
      <Row label={`${single ? 'Since last backflush' : `Group ${group}`}${due ? ' · Cleaning due' : ''}`}
        value={count.toString()} tone={due ? 'error' : 'muted'} />
      <Action destructive label={`Reset ${target}`} off={blocked} run={reset} />
    </View>
  );
}

function CleaningForm(form: CommandForm<CleaningData>) {
  const { data: { settings: { cleaning } }, blocked, run } = form;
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
    const edit: Partial<CleaningValues> = {};
    for (const key of Object.keys(values) as (keyof CleaningValues)[])
      if (values[key] !== cleaning[key]) edit[key] = values[key];
    run((commands) => commands.setCleaning(edit));
  }

  return (
    <>
      <Card className="gap-3">
        <Text variant="headline">Backflush program</Text>
        <Text variant="detail" tone="muted">These timings apply to both groups. Start and stop backflushing on the machine.</Text>
        <NumberField label="Pump time (ms)" defaultValue={pump} onChangeText={setPump} editable={!blocked} />
        <NumberField label="Pause time (ms)" defaultValue={pause} onChangeText={setPause} editable={!blocked} />
        <NumberField label="Wash cycles" defaultValue={cycle} onChangeText={setCycle} editable={!blocked} />
      </Card>
      <Card className="gap-3">
        <Text variant="headline">Cleaning reminder</Text>
        <NumberField label="Extractions per group" defaultValue={interval} onChangeText={setInterval} editable={!blocked} />
        <SinceBackflush {...form} />
        <Text variant="detail" tone="muted">Only extractions of at least five seconds count. Enter 0 to disable the reminder.</Text>
      </Card>
      {!valid && <Text variant="detail" tone="error">Enter whole numbers, a positive pump time, and 1 to 255 cycles.</Text>}
      <Action primary label="Save cleaning settings" off={blocked || !valid || !changed} run={save} />
    </>
  );
}
