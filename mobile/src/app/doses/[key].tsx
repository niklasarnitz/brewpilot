import { Redirect, Stack, useLocalSearchParams } from 'expo-router';
import { useCallback } from 'react';
import { Pressable, View } from 'react-native';
import { type MachineSettings, parseTarget, validName } from '@/ble/machine-settings';
import { buttons } from '@/ble/protocol';
import { KeySymbol } from '@/components/dose-name';
import { type CommandForm, CommandPage } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { NumberField, TextField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { useSession } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { doseKeys, doseName, dosesUnavailable, loadSettings, saveDose, weighedTarget, weighedTenths } from '@/lib/doses';
import { secondsText, tenths } from '@/lib/format';

const unit = ['pulses', 'g', 's'];
const targetHint = [
  'Enter a positive whole number of pulses.',
  'Enter 1.0 to 100.0 g, with up to one decimal.',
  'Enter seconds above 0, with up to three decimals.',
];
const useButton = () => Number(useLocalSearchParams<{ key: string }>().key);

export default function Dose() {
  const { settings } = useSession();
  const button = useButton();
  if (!doseKeys.includes(button)) return <Redirect href="/doses" />;
  return (
    <>
      <Stack.Screen options={{ title: doseName(settings, button) }} />
      <CommandPage content={DoseContent} load={loadSettings} />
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
  if (!validName(text)) return undefined;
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
  const { fill } = edits;
  const off = saver.saving || unavailable;
  const target = parseTarget(edits.text(targetField), mode);
  // The weight the draft pours, from the last shot programmed by weight.
  const weighed = data.weighed[button];
  const weight = mode === 1 ? undefined : weighedTenths(weighed, target ?? 0);
  const step = useCallback((change: number) => {
    if (weight !== undefined) fill(targetField, targetDraft(weighedTarget(weighed, weight + change), mode));
  }, [fill, mode, targetField, weighed, weight]);

  const newTarget = edits.changed.includes(targetField) ? target : undefined;
  const newName = edits.changed.includes('name') ? edits.text('name') : undefined;
  const save = useCallback(
    () => write((commands) => saveDose(commands, data, button, { target: newTarget, name: newName })),
    [button, data, newName, newTarget, write],
  );

  return (
    <>
      <View className="flex-row items-center gap-2">
        <KeySymbol button={button} />
        <Text tone="muted" variant="detail">{label}</Text>
      </View>
      {unavailable && <Notice message={`${dosesUnavailable}, then pull down to refresh.`} />}
      <Card className="gap-3">
        <TextField key={edits.id('name')} label="Name" placeholder={label} {...edits.input('name')} editable={!off} />
        <Text tone={validName(edits.text('name')) ? 'muted' : 'error'} variant="detail">
          Up to 32 UTF-8 bytes. Leave blank to use {label}.
        </Text>
        <NumberField key={edits.id(targetField)} label={`Amount (${unit[mode]})`} {...edits.input(targetField)}
          decimal={mode !== 0} editable={!off} />
        {weight !== undefined && (
          <View className="flex-row items-center justify-end">
            <Step change={-5} label="0.5 g less" off={off || weight - 5 < 10} sign="−" step={step} />
            <Text className="w-20 text-center" variant="detail">{`≈ ${tenths(weight)} g`}</Text>
            <Step change={5} label="0.5 g more" off={off || weight + 5 > 1000} sign="+" step={step} />
          </View>
        )}
        <Text tone={target === undefined ? 'error' : 'muted'} variant="detail">{targetHint[mode]} Leave blank to unset.</Text>
        {weight !== undefined && (
          <Text tone="muted" variant="detail">Weight estimated from the last shot programmed by weight.</Text>
        )}
      </Card>
      <Save {...saver} blocked={saver.blocked ?? (unavailable ? 'Dose settings are temporarily unavailable.' : undefined)}
        changed={edits.changed.length > 0} discard={edits.discard}
        invalid={edits.valid ? undefined : 'Some values are not valid. See the hints in red.'} save={save} />
    </>
  );
}

function Step({ sign, label, change, off, step }: Readonly<{
  change: number; label: string; off: boolean; sign: string; step: (change: number) => void;
}>) {
  const press = useCallback(() => step(change), [change, step]);
  return (
    <Pressable accessibilityLabel={label} accessibilityRole="button" accessibilityState={{ disabled: off }}
      className="px-4 py-1 active:opacity-60" disabled={off} hitSlop={6} onPress={press}>
      <Text tone={off ? 'muted' : 'accent'} variant="headline">{sign}</Text>
    </Pressable>
  );
}
