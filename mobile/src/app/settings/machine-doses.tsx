import { use, useState } from 'react';
import { Pressable, View } from 'react-native';
import { buttons, doseModeLabels, hasTwoGroups } from '@/ble/protocol';
import { type MachineCommands, type MachineSettings, parseTarget, validDoseName } from '@/ble/machine-settings';
import { KeySymbol } from '@/components/dose-name';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { Choice } from '@/components/ui/choice';
import { NumberField, TextField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { LinkRow } from '@/components/ui/row';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { MachineContext } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { spokenDose, weighedTarget, weighedTenths } from '@/lib/doses';
import { parseSeconds, secondsText } from '@/lib/format';

const unit = ['pulses', 'g', 's'];
const targetHint = [
  'Enter a positive whole number of pulses.',
  'Enter 1.0 to 100.0 g, with up to one decimal.',
  'Enter seconds above 0, with up to three decimals.',
];
const labels = buttons.slice(0, 4);
const loadSettings = (commands: MachineCommands) => commands.settings();

function targetDraft(value: number, mode: number) {
  if (!value) return '';
  if (mode === 2) return secondsText(value);
  return String(mode === 1 ? value / 10 : value);
}

export default function MachineDoses() {
  return <CommandPage load={loadSettings} content={DoseContent} />;
}

// A target belongs to its mode, so changing the mode drops unsaved targets.
const targetKey = (mode: number, index: number) => `target:${mode}:${index}`;
const nameKey = (index: number) => `name:${index}`;

function doseFields({ mode, targets, names }: MachineSettings) {
  return Object.fromEntries([
    ...targets.map((value, i) => [targetKey(mode, i), targetDraft(value, mode)]),
    ...names.map((name, i) => [nameKey(i), name]),
  ]) as Record<string, string>;
}

function parseDose(key: string, text: string) {
  const [field, mode] = key.split(':');
  if (field === 'target') return parseTarget(text, Number(mode));
  if (!validDoseName(text)) return undefined;
  return text.trim() ? text : '';
}

const parseTea = (_: 'tea', text: string) => parseSeconds(text, 1);

function DoseContent(form: CommandForm<MachineSettings>) {
  const { data, saver: { saving } } = form;
  const { mode, revision, teaMs } = data;
  const unavailable = data.doseState === 'unavailable';
  const doses = useEdits(doseFields(data), parseDose, unavailable);
  const tea = useEdits({ tea: teaMs ? secondsText(teaMs) : '' }, parseTea);
  const off = saving || unavailable;

  // One write each. If one fails, the rest stays on the page as unsaved.
  function save() {
    return form.save(async (commands) => {
      if (doses.changed.some((key) => key.startsWith('target')))
        await commands.setTargets(revision, labels.map((_, i) => parseTarget(doses.text(targetKey(mode, i)), mode) ?? 0));
      for (const i of labels.keys())
        if (doses.changed.includes(nameKey(i))) await commands.setName(i, doses.text(nameKey(i)));
      const next = parseTea('tea', tea.text('tea'));
      if (tea.changed.length && next !== undefined) await commands.setTea(next);
    });
  }

  function discard() {
    doses.discard();
    tea.discard();
  }

  return (
    <>
      {unavailable && (
        <Notice message="Dose settings are temporarily unavailable. Continuous still works. Wait for the machine to recover, then pull down to refresh." />
      )}
      <DoseMode key={mode} {...form} blocked={form.blocked || unavailable} />
      <DoseTargets data={data} edits={doses} off={off} />
      <Card className="gap-3">
        <Text variant="headline">Dose names</Text>
        <Text variant="detail" tone={labels.every((_, i) => validDoseName(doses.text(nameKey(i)))) ? 'muted' : 'error'}>
          Up to 32 UTF-8 bytes per name. Leave blank to use the button label.
        </Text>
        {labels.map((label, i) => (
          <TextField key={doses.id(nameKey(i))} icon={<KeySymbol button={i} />} label={label} accessibilityLabel={`${label} name`} {...doses.input(nameKey(i))} editable={!off} />
        ))}
      </Card>
      <Card className="gap-3">
        <Text variant="headline">Hot water</Text>
        <NumberField key={tea.id('tea')} label="Duration (s)" accessibilityLabel="Hot water duration in seconds" decimal {...tea.input('tea')} editable={!saving} />
        {!tea.valid && <Text variant="detail" tone="error">{targetHint[2]}</Text>}
      </Card>
      <Card className="py-0.5">
        <LinkRow label="Scale" href="/settings/scale" />
      </Card>
      <Save {...form.saver} changed={doses.changed.length + tea.changed.length > 0} save={save} discard={discard}
        blocked={form.saver.blocked ?? (unavailable && doses.changed.length ? 'Dose settings are temporarily unavailable.' : undefined)}
        invalid={doses.valid && tea.valid ? undefined : 'Some values are not valid. See the hints in red.'} />
    </>
  );
}

function DoseMode({ data: { mode, revision }, blocked, run }: CommandForm<MachineSettings>) {
  const [nextMode, setNextMode] = useState(mode);
  const twoGroups = hasTwoGroups(use(MachineContext)!.snapshot);
  return (
    <Card className="gap-3">
      <Choice label="Dose mode" options={doseModeLabels} value={nextMode} onChange={setNextMode} blocked={blocked} />
      <Text variant="detail" tone="muted">Current mode: {doseModeLabels[mode]}. {twoGroups && 'Both groups share one set of targets. '}Continuous does not use a dose target.</Text>
      <WriteAction destructive label="Change mode" waiting="Changing…" off={blocked || nextMode === mode}
        confirm={{
          title: `Switch to ${doseModeLabels[nextMode]}?`,
          message: 'This clears all four dose targets and learned corrections. Dose names and counters stay unchanged.',
          label: 'Switch mode',
        }}
        write={() => run((commands) => commands.setMode(revision, nextMode))} />
    </Card>
  );
}

function DoseTargets({ data: { mode, weighed }, edits, off }: Readonly<{
  data: MachineSettings; edits: ReturnType<typeof useEdits<string>>; off: boolean;
}>) {
  const targets = labels.map((_, i) => parseTarget(edits.text(targetKey(mode, i)), mode));
  const valid = targets.every((value) => value !== undefined);
  // The weight each draft pours, from the last shot programmed by weight.
  const weights = weighed.map((shot, i) => mode === 1 ? undefined : weighedTenths(shot, targets[i] ?? 0));
  return (
    <Card className="gap-3">
      <Text variant="headline">Dose targets</Text>
      <Text variant="detail" tone={valid ? 'muted' : 'error'}>
        {targetHint[mode]} Leave blank to unset.
      </Text>
      {labels.map((label, i) => {
        const key = targetKey(mode, i);
        const name = edits.stored(nameKey(i)).trim() || label;
        const spoken = spokenDose(name, i);
        const weight = weights[i];
        const step = (tenths: number) => edits.fill(key, targetDraft(weighedTarget(weighed[i], weight! + tenths), mode));
        return (
          <View key={label} className="gap-3">
            <NumberField key={edits.id(key)} icon={<KeySymbol button={i} />} label={`${name} (${unit[mode]})`}
              accessibilityLabel={`${spoken} (${unit[mode]})`} {...edits.input(key)} editable={!off} decimal={mode !== 0} />
            {weight !== undefined && (
              <View className="flex-row items-center justify-end">
                <Step sign="−" label={`${spoken}: 0.5 g less`} off={off || weight - 5 < 10} run={() => step(-5)} />
                <Text variant="detail" className="w-20 text-center">{`≈ ${(weight / 10).toFixed(1)} g`}</Text>
                <Step sign="+" label={`${spoken}: 0.5 g more`} off={off || weight + 5 > 1000} run={() => step(5)} />
              </View>
            )}
          </View>
        );
      })}
      {weights.some((weight) => weight !== undefined) && (
        <Text variant="detail" tone="muted">Weights come from the last shot programmed by weight.</Text>
      )}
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
