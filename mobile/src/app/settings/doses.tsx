import { use, useEffect, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { router, Stack } from 'expo-router';
import { machineCommands } from '@/ble/machine-settings';
import { buttons, errorText } from '@/ble/protocol';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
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
  const { balance, dosing, snapshot } = use(MachineContext)!;
  const [saved, setSaved] = useState(false);
  useEffect(() => {
    if (saved) router.back();
  }, [saved]);
  if (balance?.mode !== 0 || !dosing || !snapshot?.meters)
    return <Text className="p-4">Volume editing requires Volumetric mode and a flow meter.</Text>;
  const { calibrated } = doseUnit(dosing.perLitre, snapshot.groups.map((g) => g.enabled));
  return (
    <DoseForm
      key={`${calibrated.join('/')} ${dosing.pulses.join('/')}`}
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
  const invalid = pulses.some((p, i) => !p && (dosing.pulses[i] !== 0 || values[i].trim() !== ''));
  const changed = pulses.some((p, i) => p !== dosing.pulses[i]);
  useLeaveGuard(changed, saving);
  const canCalibrate = !!session.snapshot?.meters && !!session.balance;

  async function save() {
    setSaving(true);
    setError('');
    try {
      const commands = machineCommands(session.request);
      const current = await commands.settingsForEdit();
      if (current.mode !== 0 || current.targets.some((value, i) => value !== dosing.pulses[i]))
        throw new Error('Dose settings changed. Review the current values before saving.');
      await commands.setTargets(current.revision, pulses);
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
      {canCalibrate && <ScaleStatus balance={session.balance} />}
      <Text variant="detail" tone="muted">
        Program doses on the machine as usual: hold Continuous, then press the dose key. Use this
        page to fine-tune the amounts. Unused buttons can stay blank.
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
                  ? dosing.pulses[i]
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
            <Field
              className="w-32"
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
          </View>
        ))}
        <Text variant="detail" tone={invalid ? 'error' : 'muted'}>
          {invalid
            ? perLitre
              ? 'Enter a volume in ml that rounds to at least one pulse.'
              : 'Enter a positive whole number of pulses.'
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
