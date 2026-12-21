import { use, useEffect, useRef, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { Host, TextInput } from '@expo/ui';
import { router, Stack } from 'expo-router';
import { errorText, type programCommands } from '@/ble/protocol';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import { tenths } from '@/lib/shot-format';

// One weighed shot teaches a dose key its flow meter pulses. Nothing here is a saved setting.
export default function ProgramByWeight() {
  const session = use(MachineContext)!;
  const balance = session.balance!;
  const state = balance.programState;
  const [value, setValue] = useState('36.0');
  const [armed, setArmed] = useState<number>();
  const [sending, setSending] = useState(false);
  const [error, setError] = useState('');
  const shot = state === 'running' || state === 'saving';
  useLeaveGuard(false, shot);
  const latest = useRef(balance);
  useEffect(() => {
    latest.current = balance;
  });

  const target = /^\d{1,3}([.,]\d)?$/.test(value)
    ? Math.round(Number(value.replace(',', '.')) * 10)
    : 0;
  const invalid = target < 10 || target > 1000;

  const ready = state === 'armed' && armed === target;

  // Editing the field never changes the target already armed on the machine.
  function hint() {
    if (ready)
      return `Ready for ${tenths(target)} g. Place the cup on the scale, then press the dose key you want to program.`;
    const validation = 'Enter 1.0 to 100.0 g with at most one decimal.';
    if (state === 'armed') {
      const active = armed === undefined ? 'the previous weight' : `${tenths(armed)} g`;
      return `Still armed for ${active}. ${invalid ? validation : 'Tap Arm to switch to this weight.'}`;
    }
    return invalid ? validation : 'Not armed yet. Tap Arm to program the next dose key. Until then, dose keys work as usual.';
  }

  function label() {
    if (ready) return `Armed for ${tenths(target)} g`;
    return invalid ? 'Arm' : `Arm for ${tenths(target)} g`;
  }

  async function send(command: keyof typeof programCommands, grams?: number) {
    setSending(true);
    setError('');
    try {
      await latest.current.program!(command, grams);
      return true;
    } catch (e) {
      setError(errorText(e, 'Not confirmed. Check Bluetooth pairing.'));
      return false;
    } finally {
      setSending(false);
    }
  }

  useEffect(() => {
    const initial = latest.current.programState;
    if (initial !== 'running' && initial !== 'saving') void send('open');
    // Leaving before a dose key was pressed ends the session and releases the scale.
    // end() queues behind a write still in flight and checks the machine's own state.
    return () => {
      void latest.current.end().catch(() => {});
    };
    // Runs once per visit; send reads the latest session through the ref.
  }, []);

  async function arm() {
    if (await send('arm', target)) setArmed(target);
  }

  const connected = balance.link === 3 && !balance.monitorLost;
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      automaticallyAdjustKeyboardInsets
      keyboardDismissMode="on-drag"
      keyboardShouldPersistTaps="handled"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen options={{ headerBackVisible: !shot, gestureEnabled: !shot }} />
      <ScaleStatus balance={balance} starting={state === 'idle'} />

      {(state === 'open' || state === 'armed') && !connected && (
        <Text variant="detail" tone="muted">
          Turn on an Acaia, Bookoo or Felicita Arc near the machine, set it to grams and disconnect
          it from other apps.
        </Text>
      )}

      {(state === 'open' || state === 'armed') && connected && (
        <Card className="gap-3">
          <Text className="font-medium">Target weight (g)</Text>
          <View className="min-h-12 justify-center rounded-xl bg-page">
            <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
              <TextInput
                textAlign="center"
                accessibilityLabel="Target weight in grams"
                keyboardType="decimal-pad"
                editable={!sending}
                selectTextOnFocus
                defaultValue={value}
                onChangeText={setValue}
              />
            </Host>
          </View>
          <Text variant="detail" tone={invalid ? 'error' : 'muted'}>
            {hint()}
          </Text>
          {state === 'armed' && (
            <Text variant="detail" tone="muted">
              Disarms after two minutes without a dose key.
            </Text>
          )}
          <Action
            primary
            label={label()}
            off={sending || invalid || ready}
            run={() => void arm()}
          />
        </Card>
      )}

      {shot && (
        <Card className="gap-2">
          <Text className="font-medium">
            {state === 'saving' ? 'Saving…' : 'Programming…'}
          </Text>
          <Text variant="detail" tone="muted">
            {state === 'saving' && 'Leave the cup on the scale until the dose is saved.'}
            {state === 'running' && armed !== undefined && `The shot stops at ${tenths(armed)} g. `}
            {state === 'running' && 'Press STOP to cancel.'}
          </Text>
        </Card>
      )}

      {state === 'saved' && (
        <Card className="gap-2">
          <Text className="font-medium">Dose saved</Text>
          <Text variant="detail" tone="muted">
            In volumetric mode, this key now pours the saved amount using the flow meter.
          </Text>
        </Card>
      )}

      {state === 'failed' && (
        <Card className="gap-2">
          <Text className="font-medium" tone="error">
            Not saved
          </Text>
          <Text variant="detail" tone="muted">
            The shot was stopped, the scale dropped out, or two minutes passed without a dose key.
            The key keeps its previous amount.
          </Text>
        </Card>
      )}

      {!!error && (
        <Text accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}

      {(state === 'saved' || state === 'failed') && (
        <>
          <Action primary label="Done" run={() => router.back()} />
          <Action label="Program another dose" off={sending} run={() => void send('open')} />
        </>
      )}
    </ScrollView>
  );
}
