import { Fragment, useState } from 'react';
import { Pressable, View } from 'react-native';
import { router } from 'expo-router';
import { buttons, doseModeLabels } from '@/ble/protocol';
import { type MachineCommands, type MachineSettings, parseTarget, parseUnsigned, validDoseName } from '@/ble/machine-settings';
import { Choice, CommandPage, type CommandForm, NumberField } from '@/components/machine/command-page';
import { confirmChange } from '@/lib/confirm-change';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';
import { reconcileDoseFields, weighedTarget, weighedTenths } from '@/lib/doses';

const unit = ['pulses', 'g', 'ms'];
const labels = buttons.slice(0, 4);
const loadSettings = (commands: MachineCommands) => commands.settingsForEdit();

function targetDraft(value: number, mode: number) {
  if (!value) return '';
  return String(mode === 1 ? value / 10 : value);
}

export default function MachineDoses() {
  return <CommandPage load={loadSettings} content={DoseContent} />;
}

function DoseContent(form: CommandForm<MachineSettings>) {
  const { mode, doseState, teaMs } = form.data;
  return (
    <>
      <DoseEditor key={`${mode}:${doseState === 'unreadable'}`} {...form} />
      <TeaEditor key={teaMs} {...form} />
      <Action label="Scale assignment" run={() => router.push('/settings/scale-assignment')} />
    </>
  );
}

function doseFields(data: MachineSettings) {
  if (data.doseState === 'unreadable') return { names: labels.map(() => ''), targets: labels.map(() => '') };
  return { names: data.names, targets: data.targets.map((value) => targetDraft(value, data.mode)) };
}

function DoseEditor({ data, blocked: busy, run }: CommandForm<MachineSettings>) {
  const { revision, mode, doseState } = data;
  const replacing = doseState === 'unreadable';
  const unavailable = doseState === 'unavailable';
  const blocked = busy || unavailable;
  const [nextMode, setNextMode] = useState(mode);
  const [edit, setEdit] = useState(() => {
    const fields = doseFields(data);
    return { data, fields, ...fields };
  });
  if (edit.data !== data && !unavailable) {
    const fields = doseFields(data);
    setEdit({ data, fields, targets: reconcileDoseFields(edit.targets, edit.fields.targets, fields.targets),
      names: reconcileDoseFields(edit.names, edit.fields.names, fields.names) });
  }
  const { names, targets: drafts, fields } = edit;
  const targetMode = replacing ? nextMode : mode;
  const targets = drafts.map((draft) => parseTarget(draft, targetMode));
  const validTargets = targets.every((value) => value !== undefined);
  const canSaveTargets = validTargets && targets.some((value, i) => value !== data.targets[i]);
  // The weight each draft pours, from the last shot programmed by weight. Steps remount their field.
  const weights = data.weighed.map((weighed, i) => replacing || mode === 1 ? undefined : weighedTenths(weighed, targets[i] ?? 0));
  const [steps, setSteps] = useState([0, 0, 0, 0]);

  function step(index: number, tenths: number) {
    const target = String(weighedTarget(data.weighed[index], weights[index]! + tenths));
    setEdit((old) => ({ ...old, targets: old.targets.map((item, i) => i === index ? target : item) }));
    setSteps((old) => old.map((count, i) => i === index ? count + 1 : count));
  }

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
      {unavailable && <Text tone="error" accessibilityRole="alert">
        Dose settings are temporarily unavailable. Continuous still works. Wait for the machine to recover, then refresh.
      </Text>}
      {replacing && (
        <Card className="gap-2">
          <Text variant="headline" tone="error" accessibilityRole="alert">Dose settings unreadable</Text>
          <Text variant="detail">Automatic dosing is unavailable. Continuous still works. To recover, enter the full replacement below.</Text>
        </Card>
      )}
      <Card className="gap-3">
        <Choice label="Dose mode" options={doseModeLabels} value={nextMode} onChange={setNextMode} blocked={blocked} />
        {!replacing && (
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
        {labels.map((label, i) => {
          const name = fields.names[i].trim() || label;
          const weight = weights[i];
          return (
            <Fragment key={label}>
              <NumberField key={JSON.stringify([label, fields.targets[i], steps[i]])} label={`${name} (${unit[targetMode]})`}
                initial={drafts[i]} blocked={blocked} decimal={targetMode === 1}
                onChange={(value) => setEdit((old) => ({ ...old, targets: old.targets.map((item, index) => index === i ? value : item) }))} />
              {weight !== undefined && (
                <View className="flex-row items-center justify-end">
                  <Step sign="−" label={`${name}: 0.5 g less`} off={blocked || weight - 5 < 10} run={() => step(i, -5)} />
                  <Text variant="detail" className="w-20 text-center">{`≈ ${(weight / 10).toFixed(1)} g`}</Text>
                  <Step sign="+" label={`${name}: 0.5 g more`} off={blocked || weight + 5 > 1000} run={() => step(i, 5)} />
                </View>
              )}
            </Fragment>
          );
        })}
        {weights.some((weight) => weight !== undefined) && (
          <Text variant="detail" tone="muted">Weights come from the last shot programmed by weight.</Text>
        )}
        {!replacing && (
          <Action primary label="Save targets" off={blocked || !canSaveTargets}
            run={() => { if (validTargets) run((commands) => commands.setTargets(revision, targets)); }} />
        )}
      </Card>
      <Card className="gap-3">
        <Text variant="headline">Dose names</Text>
        <Text variant="detail" tone={names.every(validDoseName) ? 'muted' : 'error'}>Up to 32 UTF-8 bytes per name. Leave blank to use the button label.</Text>
        {labels.map((label, index) => (
          <DoseName key={JSON.stringify([label, fields.names[index]])} label={label} name={names[index]} blocked={blocked} onEdit={(value) =>
            setEdit((old) => ({ ...old, names: old.names.map((item, i) => i === index ? value : item) }))}
          onSave={replacing || data.names[index] === names[index] ? undefined :
            () => run((commands) => commands.setName(index, names[index]))} />
        ))}
      </Card>
      {replacing && (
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

function Step({ sign, label, off, run }: Readonly<{ sign: string; label: string; off: boolean; run: () => void }>) {
  return (
    <Pressable accessibilityRole="button" accessibilityLabel={label} accessibilityState={{ disabled: off }} disabled={off}
      onPress={run} hitSlop={6} className="px-4 py-1 active:opacity-60">
      <Text variant="headline" tone={off ? 'muted' : 'accent'}>{sign}</Text>
    </Pressable>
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
