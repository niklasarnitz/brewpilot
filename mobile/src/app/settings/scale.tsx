import { use, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { Host, Picker } from '@expo/ui';
import { router, Stack } from 'expo-router';
import { buttons, doseModeLabels, errorText, scaleModes } from '@/ble/protocol';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';
import { MachineContext, supportsCommands } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import { isBusy } from '@/lib/activities';
import { supportsWeightLearning } from '@/lib/program-progress';

const descriptions = [
  'The machine uses saved flow meter pulses. The scale stays off.',
  'Dose buttons use the scale and stop at the target weight. Continuous pours stop manually.',
  'Dose buttons stop after the saved duration. The scale stays off.',
];
// Without flow meters there are no pulses to stop a volumetric dose.
const noMeters = 'The scale stays off. Without flow meters, stop shots with STOP.';

export default function ScaleSettings() {
  const session = use(MachineContext)!;
  const balance = session.balance!;
  const busy = isBusy(session);
  // Keep untouched fields live when Home Assistant changes a setting on this screen.
  const [draftMode, setMode] = useState<number>();
  const [edits, setEdits] = useState<Record<number, string>>({});
  const allowsUnset = balance.version === 2;
  const mode = draftMode ?? balance.mode;
  const canProgram = supportsWeightLearning(mode, !!balance.program, supportsCommands(session)) &&
    (mode === 2 || !!session.snapshot?.meters);
  const values = balance.targets.map((t, i) => edits[i] ?? (t || !allowsUnset ? (t / 10).toFixed(1) : ''));
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState('');
  const usesScale = mode === 1;
  const targets = !usesScale
    ? balance.targets
    : values.map((v) => {
        if (!v && allowsUnset) return 0;
        return /^\d{1,3}([.,]\d)?$/.test(v) ? Math.round(Number(v.replace(',', '.')) * 10) : NaN;
      });
  const invalid = usesScale && targets.some((t) => !(t >= 10 && t <= 1000) && !(allowsUnset && t === 0));
  const changed = mode !== balance.mode || targets.some((t, i) => t !== balance.targets[i]);
  const leave = useLeaveGuard(changed, saving);

  async function save() {
    setSaving(true);
    setError('');
    try {
      await balance.save(mode, targets);
      leave();
    } catch (e) {
      setError(errorText(e, 'Save not confirmed. Check Bluetooth pairing.'));
    } finally {
      setSaving(false);
    }
  }

  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      automaticallyAdjustKeyboardInsets
      keyboardDismissMode="on-drag"
      keyboardShouldPersistTaps="handled"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen options={{ headerBackVisible: !saving, gestureEnabled: !saving }} />
      <ScaleStatus balance={balance} />
      <Card className="gap-3">
        <View className="flex-row flex-wrap items-center justify-between">
          <Text className="font-medium">Dose mode</Text>
          {balance.version === 2 ? (
            <Text>{doseModeLabels[mode]}</Text>
          ) : (
            <Host matchContents>
              <Picker
                accessibilityLabel="Dose mode"
                selectedValue={mode}
                enabled={!saving}
                onValueChange={setMode}
              >
                {scaleModes.map((label, i) => (
                  <Picker.Item key={label} label={label} value={i} />
                ))}
              </Picker>
            </Host>
          )}
        </View>
        <Text variant="detail" tone="muted">
          {mode === 0 && !session.snapshot?.meters ? noMeters : descriptions[mode]}
        </Text>
      </Card>
      {usesScale && (
        <Card className="gap-3">
          <Text className="font-medium">Dose targets (g)</Text>
          <View className="flex-row gap-2">
            {values.map((v, i) => (
              <View key={i} className="flex-1 gap-2">
                <Text variant="detail" tone="muted" className="text-center">
                  Dose {i + 1}
                </Text>
                <Field
                  key={balance.targets[i]}
                  textAlign="center"
                  accessibilityLabel={`${buttons[i]} in grams`}
                  keyboardType="decimal-pad"
                  editable={!saving}
                  selectTextOnFocus
                  defaultValue={v}
                  onChangeText={(text) => setEdits((old) => ({ ...old, [i]: text }))}
                />
              </View>
            ))}
          </View>
          <Text variant="detail" tone={invalid ? 'error' : 'muted'}>
            {invalid
              ? 'Enter 1.0 to 100.0 g with at most one decimal.'
              : 'BrewPilot learns how much coffee flows after each dose stops.'}
            {allowsUnset && ' Leave a target blank to unset it.'}
          </Text>
        </Card>
      )}
      <Text variant="detail" tone="muted">
        Brew by weight supports Acaia, Bookoo and Felicita Arc scales.
      </Text>
      {canProgram && (
        <Card className="gap-3">
          <Text className="font-medium">Program by weight</Text>
          <Text variant="detail" tone="muted">
            {mode === 2
              ? 'Teach one dose key how long to pour by weighing a single shot.'
              : 'Teach one dose key how much water to use by weighing a single shot.'}
          </Text>
          <Action
            label="Program by weight"
            off={saving || changed || busy || balance.monitorLost}
            run={() => router.push('/settings/program')}
          />
        </Card>
      )}
      {!!error && (
        <Text accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}
      <Action
        primary
        label={saving ? 'Saving…' : 'Save'}
        off={saving || busy || !changed || invalid}
        run={() => void save()}
      />
      {busy && !saving && (
        <Text variant="detail" tone="muted" className="text-center">
          Saving is available when the machine is idle.
        </Text>
      )}
    </ScrollView>
  );
}
