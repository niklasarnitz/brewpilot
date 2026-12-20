import { use, useEffect, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { Host, TextInput } from '@expo/ui';
import { router, Stack } from 'expo-router';
import { buttons, errorText } from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import { isBusy } from '@/lib/activities';
import { doseDrafts, doseUnit, parseDose, toMl } from '@/lib/doses';

// The form's drafts are text in the current unit (ml or pulses), so it remounts when a
// calibration changes. Otherwise "70" typed as pulses would be read as 70 ml.
// It also remounts when the machine's doses change, for example one programmed on its panel:
// unsaved edits are dropped, so Save never writes an old amount over a learned one.
// A save changes the doses as well, so going back after it happens here, outside the form.
export default function Doses() {
  const { dosing, snapshot } = use(MachineContext)!;
  const { calibrated } = doseUnit(
    dosing!.perLitre,
    snapshot!.groups.map((g) => g.enabled),
  );
  const [saved, setSaved] = useState(false);
  useEffect(() => {
    if (saved) router.back();
  }, [saved]);
  return (
    <DoseForm
      key={`${calibrated.join('/')} ${dosing!.pulses.join('/')}`}
      onSaved={() => setSaved(true)}
    />
  );
}

// Doses are shared by both groups; each group converts pulses with its own flow meter calibration.
function DoseForm({ onSaved }: Readonly<{ onSaved: () => void }>) {
  const session = use(MachineContext)!;
  const dosing = session.dosing!;
  const busy = isBusy(session);
  const active = session.snapshot!.groups.map((g) => g.enabled);
  // Edit in ml of the first calibrated active group, else in pulses.
  const { calibrated, perLitre, other } = doseUnit(dosing.perLitre, active);
  const [values, setValues] = useState(doseDrafts(dosing.pulses, perLitre));
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState('');
  const pulses = values.map((v) => parseDose(v, perLitre));
  const invalid = pulses.some((p) => !p);
  const changed = pulses.some((p, i) => p !== dosing.pulses[i]);
  useLeaveGuard(changed, saving);
  const canCalibrate = !!session.snapshot?.meters && !!session.balance;

  async function save() {
    setSaving(true);
    setError('');
    try {
      await dosing.save(pulses);
      onSaved();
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
      <Text variant="detail" tone="muted">
        Program doses on the machine as usual: hold Continuous, then press the dose key. Use this
        page to fine-tune the amounts.
      </Text>
      <Card className="gap-3">
        <Text className="font-medium">
          {perLitre
            ? `Doses (ml${calibrated.filter(Boolean).length > 1 ? ', group 1' : ''})`
            : 'Doses (flow meter pulses)'}
        </Text>
        {buttons.slice(0, 4).map((label, i) => (
          <View key={label} className="flex-row items-center gap-3">
            <View className="flex-1 gap-0.5">
              <Text>{label}</Text>
              <Text variant="detail" tone="muted">
                {!pulses[i]
                  ? dosing.pulses[i] > 9999
                    ? `${dosing.pulses[i]} pulses on the machine, above 9999`
                    : dosing.pulses[i]
                      ? ' '
                      : 'Not programmed'
                  : [
                      perLitre && `${pulses[i]} pulses`,
                      other && `Group 2 · ${toMl(pulses[i], other).toFixed(1)} ml`,
                    ]
                      .filter(Boolean)
                      .join(' · ') || ' '}
              </Text>
            </View>
            <View className="min-h-12 w-28 justify-center rounded-xl bg-page">
              <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
                <TextInput
                  textAlign="center"
                  accessibilityLabel={`${label} in ${perLitre ? 'millilitres' : 'pulses'}`}
                  keyboardType={perLitre ? 'decimal-pad' : 'number-pad'}
                  editable={!saving && !busy}
                  selectTextOnFocus
                  defaultValue={values[i]}
                  onChangeText={(text) =>
                    setValues((old) => old.map((item, j) => (j === i ? text : item)))
                  }
                />
              </Host>
            </View>
          </View>
        ))}
        <Text variant="detail" tone={invalid ? 'error' : 'muted'}>
          {invalid
            ? perLitre
              ? 'Enter every dose in ml with at most one decimal, up to 9999 pulses.'
              : 'Enter 1 to 9999 pulses for every dose.'
            : perLitre
              ? 'Both groups use the same pulse counts. Group amounts differ when their flow meters do.'
              : 'Calibrate a flow meter to edit doses in ml.'}
        </Text>
      </Card>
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
      {canCalibrate && (
        <Card className="gap-3">
          <Text className="font-medium">Flow meter calibration</Text>
          {active.map(
            (on, i) =>
              on && (
                <View key={i} className="flex-row items-center gap-3">
                  <View className="flex-1 gap-0.5">
                    <Text>Group {i + 1}</Text>
                    <Text variant="detail" tone="muted">
                      {dosing.perLitre[i]
                        ? `${dosing.perLitre[i]} pulses per litre · ${(1000 / dosing.perLitre[i]).toFixed(3)} ml per pulse`
                        : 'Not calibrated'}
                    </Text>
                  </View>
                  <Action
                    label="Calibrate"
                    off={busy || changed || saving}
                    run={() =>
                      router.push({ pathname: '/settings/calibrate', params: { group: i + 1 } })
                    }
                  />
                </View>
              ),
          )}
          <Text variant="detail" tone="muted">
            Weighs 200 ml of water on the Bluetooth scale to measure how many pulses the flow meter
            counts per litre.
          </Text>
        </Card>
      )}
    </ScrollView>
  );
}
