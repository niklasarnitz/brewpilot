import { use } from 'react';
import { Pressable, View } from 'react-native';
import { Redirect, Stack, useLocalSearchParams } from 'expo-router';
import { buttons } from '@/ble/protocol';
import { type MachineCommands, type MachineSettings, parseTarget, validDoseName } from '@/ble/machine-settings';
import { KeySymbol } from '@/components/dose-name';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { NumberField, TextField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { doseKeys, doseName, dosesUnavailable, saveDose, weighedTarget, weighedTenths } from '@/lib/doses';
import { secondsText } from '@/lib/format';

const unit = ['pulses', 'g', 's'];
const targetHint = [
  'Enter a positive whole number of pulses.',
  'Enter 1.0 to 100.0 g, with up to one decimal.',
  'Enter seconds above 0, with up to three decimals.',
];
const loadSettings = (commands: MachineCommands) => commands.settings();
const useButton = () => Number(useLocalSearchParams<{ key: string }>().key);

export default function Dose() {
  const { settings } = use(MachineContext)!;
  const button = useButton();
  if (!doseKeys.includes(button)) return <Redirect href="/doses" />;
  return (
    <>
      <Stack.Screen options={{ title: doseName(settings, button) }} />
      <CommandPage load={loadSettings} content={DoseContent} />
    </>
  );
}

function targetDraft(value: number, mode: number) {
  if (!value) return '';
  if (mode === 2) return secondsText(value);
  return String(mode === 1 ? value / 10 : value);
}

function parseDose(field: string, text: string) {
  const [kind, mode] = field.split(':');
  if (kind === 'target') return parseTarget(text, Number(mode));
  if (!validDoseName(text)) return undefined;
  return text.trim() ? text : '';
}

function DoseContent({ data, save: write, saver }: CommandForm<MachineSettings>) {
  const button = useButton();
  const { mode } = data;
  const label = buttons[button];
  const unavailable = data.doseState === 'unavailable';
  // A target belongs to its mode, so changing the mode elsewhere drops an unsaved one.
  const targetField = `target:${mode}`;
  const edits = useEdits<string>({ name: data.names[button], [targetField]: targetDraft(data.targets[button], mode) }, parseDose, unavailable);
  const off = saver.saving || unavailable;
  const target = parseTarget(edits.text(targetField), mode);
  // The weight the draft pours, from the last shot programmed by weight.
  const weighed = data.weighed[button];
  const weight = mode === 1 ? undefined : weighedTenths(weighed, target ?? 0);
  const step = (tenths: number) => edits.fill(targetField, targetDraft(weighedTarget(weighed, weight! + tenths), mode));

  function save() {
    return write((commands) => saveDose(commands, data, button, {
      target: edits.changed.includes(targetField) ? target : undefined,
      name: edits.changed.includes('name') ? edits.text('name') : undefined,
    }));
  }

  return (
    <>
      <View className="flex-row items-center gap-2">
        <KeySymbol button={button} />
        <Text variant="detail" tone="muted">{label}</Text>
      </View>
      {unavailable && <Notice message={`${dosesUnavailable}, then pull down to refresh.`} />}
      <Card className="gap-3">
        <TextField key={edits.id('name')} label="Name" placeholder={label} {...edits.input('name')} editable={!off} />
        <Text variant="detail" tone={validDoseName(edits.text('name')) ? 'muted' : 'error'}>
          Up to 32 UTF-8 bytes. Leave blank to use {label}.
        </Text>
        <NumberField key={edits.id(targetField)} label={`Amount (${unit[mode]})`} {...edits.input(targetField)} editable={!off} decimal={mode !== 0} />
        {weight !== undefined && (
          <View className="flex-row items-center justify-end">
            <Step sign="−" label="0.5 g less" off={off || weight - 5 < 10} run={() => step(-5)} />
            <Text variant="detail" className="w-20 text-center">{`≈ ${(weight / 10).toFixed(1)} g`}</Text>
            <Step sign="+" label="0.5 g more" off={off || weight + 5 > 1000} run={() => step(5)} />
          </View>
        )}
        <Text variant="detail" tone={target === undefined ? 'error' : 'muted'}>{targetHint[mode]} Leave blank to unset.</Text>
        {weight !== undefined && (
          <Text variant="detail" tone="muted">Weight estimated from the last shot programmed by weight.</Text>
        )}
      </Card>
      <Save {...saver} changed={edits.changed.length > 0} save={save} discard={edits.discard}
        blocked={saver.blocked ?? (unavailable ? 'Dose settings are temporarily unavailable.' : undefined)}
        invalid={edits.valid ? undefined : 'Some values are not valid. See the hints in red.'} />
    </>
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
