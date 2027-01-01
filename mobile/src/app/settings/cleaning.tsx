import { useCallback } from 'react';
import { cleaningLimits, type Cleaning as CleaningValues, type MachineCommands, parseUnsigned } from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { type CommandForm, CommandPage } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { NumberField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { Row } from '@/components/ui/row';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { VStack } from '@/components/ui/vstack';
import { WriteAction } from '@/components/ui/write-action';
import { useSession } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { formatCount, parseSeconds, secondsText } from '@/lib/format';

async function load(commands: MachineCommands) {
  const settings = await commands.settings();
  const counts = await commands.counters().catch(() => undefined);
  return { settings, counts };
}

type CleaningData = Awaited<ReturnType<typeof load>>;

export default function Cleaning() {
  return <CommandPage content={CleaningContent} load={load} />;
}

// Ranges as in the machine protocol.
const parsers: Record<keyof CleaningValues, (text: string) => number | undefined> = {
  pumpMs: (text) => parseSeconds(text, 1, cleaningLimits.phaseMs),
  pauseMs: (text) => parseSeconds(text, 0, cleaningLimits.phaseMs),
  cycles: (text) => parseUnsigned(text, 1, cleaningLimits.cycles),
  reminderEvery: (text) => parseUnsigned(text),
};
const parse = (key: keyof CleaningValues, text: string) => parsers[key](text);

function CleaningContent(form: CommandForm<CleaningData>) {
  const { cleaningState, cleaning } = form.data.settings;
  const { save: write, saver: { saving } } = form;
  const twoGroups = hasTwoGroups(useSession().snapshot);
  const unavailable = cleaningState === 'unavailable';
  const edits = useEdits({
    pumpMs: secondsText(cleaning.pumpMs),
    pauseMs: secondsText(cleaning.pauseMs),
    cycles: String(cleaning.cycles),
    reminderEvery: String(cleaning.reminderEvery),
  }, parse, unavailable);

  const { changed, text } = edits;
  const save = useCallback(() => {
    const edit: Partial<CleaningValues> = {};
    for (const key of changed) edit[key] = parse(key, text(key));
    return write((commands) => commands.setCleaning(edit));
  }, [changed, text, write]);

  return (
    <>
      {unavailable ? (
        <Notice message="Cleaning settings are temporarily unavailable. Wait until the machine is idle, then pull down to refresh." />
      ) : (
        <Card spacing={3}>
          <Text variant="headline">Backflush program</Text>
          <Text tone="muted" variant="detail">{twoGroups && 'Applies to both groups. '}Start and stop backflushing on the machine.</Text>
          <NumberField key={edits.id('pumpMs')} decimal label="Pump time (s)" {...edits.input('pumpMs')} editable={!saving} />
          <NumberField key={edits.id('pauseMs')} decimal label="Pause (s)" {...edits.input('pauseMs')} editable={!saving} />
          <NumberField key={edits.id('cycles')} label="Wash cycles" {...edits.input('cycles')} editable={!saving} />
        </Card>
      )}
      <Card spacing={3}>
        <Text variant="headline">Cleaning reminder</Text>
        {!unavailable && (
          <NumberField key={edits.id('reminderEvery')} label="Remind after (shots)" {...edits.input('reminderEvery')} editable={!saving} />
        )}
        <SinceBackflush {...form} />
        {!unavailable && (
          <Text tone="muted" variant="detail">Only shots of 5 s or more count{twoGroups && ', separately for each group'}. 0 turns the reminder off.</Text>
        )}
      </Card>
      <Save {...form.saver}
        blocked={form.saver.blocked ?? (unavailable ? 'Cleaning settings are temporarily unavailable.' : undefined)}
        changed={changed.length > 0} discard={edits.discard}
        invalid={edits.valid ? undefined : 'Enter a pump time above 0, a pump time and pause of at most 20 s, and 1 to 10 cycles. Times allow up to three decimals, the rest whole numbers.'}
        save={save} />
    </>
  );
}

function SinceBackflush({ data: { counts }, blocked, run }: CommandForm<CleaningData>) {
  const { snapshot } = useSession();
  const active = snapshot?.groups.flatMap((group, i) => group.enabled ? [i + 1] : []) ?? [];
  if (!counts) return <Notice message="Could not read the shots since the last backflush. Pull down to try again." />;
  const single = active.length === 1;
  return (
    <>
      {!counts.reliable && <Notice message="Stored counters are unavailable or not yet saved. Displayed counts may be incomplete." />}
      {active.length > 1 && <Text tone="muted" variant="detail">Since last backflush</Text>}
      {active.map((group) => (
        <GroupCount key={group} blocked={blocked} count={counts.sinceCleaning[group - 1]} due={counts.reminders[group - 1]} group={group}
          run={run} single={single} />
      ))}
    </>
  );
}

function GroupCount({ group, single, count, due, blocked, run }: Pick<CommandForm<CleaningData>, 'blocked' | 'run'> & Readonly<{
  count: bigint; due: boolean; group: number; single: boolean;
}>) {
  const target = single ? 'cleaning count' : `group ${group} cleaning count`;
  const reset = useCallback(() => run((commands) => commands.reset({ scope: 'cleaning', group })), [group, run]);
  return (
    <VStack spacing={1}>
      <Row label={`${single ? 'Since last backflush' : `Group ${group}`}${due ? ' · Cleaning due' : ''}`}
        tone={due ? 'error' : 'muted'} value={`${formatCount(count)} ${count === 1n ? 'shot' : 'shots'}`} />
      <WriteAction
        confirm={{ title: `Reset ${target}?`, message: 'Usage counters stay unchanged. The reset saves when the machine is idle.', label: 'Reset' }}
        destructive label={`Reset ${target}`} off={blocked} waiting="Resetting…" write={reset} />
    </VStack>
  );
}
