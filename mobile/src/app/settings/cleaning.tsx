import { useState } from 'react';
import { type Cleaning as CleaningValues, type MachineSettings, parseUnsigned } from '@/ble/machine-settings';
import { CommandPage, type CommandForm, loadSettings, NumberField } from '@/components/machine/command-page';
import { confirmChange } from '@/lib/confirm-change';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';

export default function Cleaning() {
  return <CommandPage load={loadSettings} content={CleaningContent} />;
}

function CleaningContent(form: CommandForm<MachineSettings>) {
  if (form.data.cleaningState === 'unavailable')
    return <Text accessibilityRole="alert" tone="error">Cleaning settings are temporarily unavailable. Wait until the machine is idle, then refresh.</Text>;
  return <CleaningForm key={JSON.stringify([form.data.cleaningState, form.data.cleaning])} {...form} />;
}

function CleaningForm({ data, blocked, run }: CommandForm<MachineSettings>) {
  const { cleaning } = data;
  const repair = data.cleaningState === 'unreadable';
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
        <Text variant="detail" tone="muted">Only extractions of at least five seconds count. Enter 0 to disable the reminder.</Text>
      </Card>
      {!valid && <Text tone="error">Enter whole numbers, a positive pump time, and 1 to 255 cycles.</Text>}
      <Action primary label={repair ? 'Replace cleaning settings' : 'Save cleaning settings'}
        off={blocked || !valid || (!repair && !changed)} run={save} />
    </>
  );
}
