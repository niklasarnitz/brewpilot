import { useState } from 'react';
import { router } from 'expo-router';
import { buttons, doseModeLabels } from '@/ble/protocol';
import { type MachineSettings, parseTarget, parseUnsigned, validDoseName } from '@/ble/machine-settings';
import { Choice, CommandPage, type CommandForm, confirmChange, loadSettings, NumberField } from '@/components/machine/command-page';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';

const unit = ['pulses', 'g', 'ms'];
const labels = buttons.slice(0, 4);

function targetDraft(value: number, mode: number) {
  if (!value) return '';
  return String(mode === 1 ? value / 10 : value);
}

export default function MachineDoses() {
  return <CommandPage load={loadSettings} content={DoseContent} />;
}

function DoseContent(form: CommandForm<MachineSettings>) {
  const { revision, mode, doseFault, targets, names, teaMs } = form.data;
  return (
    <>
      <DoseEditor key={JSON.stringify([revision, mode, doseFault, targets, names])} {...form} />
      <TeaEditor key={teaMs} {...form} />
      <Action label="Scale assignment" run={() => router.push('/settings/scale-assignment')} />
    </>
  );
}

function DoseEditor({ data, blocked, run }: CommandForm<MachineSettings>) {
  const { revision, mode, doseFault } = data;
  const [nextMode, setMode] = useState(mode);
  const [names, setNames] = useState(doseFault ? labels.map(() => '') : data.names);
  const [drafts, setDrafts] = useState(doseFault ? labels.map(() => '') : data.targets.map((value) => targetDraft(value, mode)));
  const targetMode = doseFault ? nextMode : mode;
  const targets = drafts.map((draft) => parseTarget(draft, targetMode));
  const validTargets = targets.every((value) => value !== undefined);
  const canSaveTargets = validTargets && targets.some((value, i) => value !== data.targets[i]);

  function changeMode() {
    confirmChange(`Switch to ${doseModeLabels[nextMode]}?`,
      'This clears all four dose targets and learned corrections. Dose names and counters stay unchanged.',
      'Switch mode', () => run((commands) => commands.setMode(revision, nextMode)));
  }

  function repair() {
    if (!validTargets || !names.every(validDoseName)) return;
    confirmChange('Replace unreadable dose settings?',
      'The machine will replace all four targets and names with the values on this screen. Blank targets remain unset.',
      'Replace settings', () => run((commands) => commands.repairDoses(revision, nextMode, targets, names)));
  }

  return (
    <>
      {doseFault && (
        <Card className="gap-2">
          <Text variant="headline" tone="error" accessibilityRole="alert">Dose settings unreadable</Text>
          <Text variant="detail">Automatic dosing is unavailable. Continuous still works. To recover, enter the full replacement below.</Text>
        </Card>
      )}
      <Card className="gap-3">
        <Choice label="Dose mode" options={doseModeLabels} value={nextMode} onChange={setMode} blocked={blocked} />
        {!doseFault && (
          <>
            <Text variant="detail" tone="muted">Current mode: {doseModeLabels[mode]}. Both groups share one set of targets. Continuous does not use a dose target.</Text>
            <Action label="Change mode" off={blocked || nextMode === mode} run={changeMode} />
          </>
        )}
      </Card>
      <Card className="gap-3">
        <Text variant="headline">Shared dose targets</Text>
        <Text variant="detail" tone={validTargets ? 'muted' : 'error'}>
          {targetMode === 1 ? 'Enter 1.0 to 100.0 g, with up to one decimal.' : `Enter a positive whole number of ${unit[targetMode]}.`} Leave blank to unset.
        </Text>
        {labels.map((label, i) => (
          <NumberField key={label} label={`${doseFault ? label : data.names[i] || label} (${unit[targetMode]})`}
            initial={drafts[i]} blocked={blocked} decimal={targetMode === 1}
            onChange={(value) => setDrafts((old) => old.map((item, index) => index === i ? value : item))} />
        ))}
        {!doseFault && (
          <Action primary label="Save targets" off={blocked || !canSaveTargets}
            run={() => { if (validTargets) run((commands) => commands.setTargets(revision, targets)); }} />
        )}
      </Card>
      <Card className="gap-3">
        <Text variant="headline">Dose names</Text>
        <Text variant="detail" tone={names.every(validDoseName) ? 'muted' : 'error'}>Up to 32 UTF-8 bytes per name. Leave blank to use the button label.</Text>
        {labels.map((label, index) => (
          <DoseName key={label} label={label} name={names[index]} blocked={blocked} onEdit={(value) =>
            setNames((old) => old.map((item, i) => i === index ? value : item))}
          onSave={doseFault || data.names[index] === names[index] ? undefined :
            () => run((commands) => commands.setName(index, names[index]))} />
        ))}
      </Card>
      {doseFault && (
        <Action primary label="Replace dose settings" off={blocked || !validTargets || !names.every(validDoseName)} run={repair} />
      )}
    </>
  );
}

function TeaEditor({ data, blocked, run }: CommandForm<MachineSettings>) {
  const [tea, setTea] = useState(String(data.teaMs || ''));
  const teaMs = parseUnsigned(tea, 1);
  return (
    <Card className="gap-3">
      <Text variant="headline">Hot water</Text>
      <NumberField label="Tea duration (ms)" initial={tea} onChange={setTea} blocked={blocked} />
      <Action label="Save duration" off={blocked || teaMs === undefined || teaMs === data.teaMs}
        run={() => { if (teaMs !== undefined) run((commands) => commands.setTea(teaMs)); }} />
    </Card>
  );
}

function DoseName({ label, name, blocked, onEdit, onSave }: Readonly<{
  label: string; name: string; blocked: boolean; onEdit: (name: string) => void; onSave?: () => void;
}>) {
  return (
    <>
      <Text variant="detail" tone="muted">{label}</Text>
      <Field accessibilityLabel={`${label} name`} defaultValue={name} editable={!blocked} onChangeText={onEdit} />
      {onSave && <Action label={`Save ${label.toLowerCase()} name`} off={blocked || !validDoseName(name)} run={onSave} />}
    </>
  );
}
