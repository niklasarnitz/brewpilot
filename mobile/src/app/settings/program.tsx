import { use, useEffect, useRef, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { Host, TextInput } from '@expo/ui';
import { router, Stack } from 'expo-router';
import { scaleLinks, type programCommands } from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';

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

  async function send(command: keyof typeof programCommands, grams?: number) {
    setSending(true);
    setError('');
    try {
      await latest.current.program(command, grams);
      return true;
    } catch (e) {
      setError(
        e instanceof Error && !('errorCode' in e)
          ? e.message
          : 'Not confirmed. Check Bluetooth pairing.',
      );
      return false;
    } finally {
      setSending(false);
    }
  }

  useEffect(() => {
    const initial = latest.current.programState;
    if (initial !== 'running' && initial !== 'saving') void send('open');
    // Leaving before a dose key was pressed ends the session and releases the scale.
    return () => {
      const current = latest.current;
      if (current.programState === 'open' || current.programState === 'armed')
        void current.program('cancel').catch(() => {});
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
      <Card className="flex-row flex-wrap items-center gap-3">
        <View className="flex-1 gap-1">
          <Text variant="detail" tone={balance.link === 4 ? 'error' : 'muted'}>
            Scale
          </Text>
          <Text>
            {balance.monitorLost
              ? 'Updates unavailable'
              : state === 'idle'
                ? 'Starting…'
                : scaleLinks[balance.link]}
          </Text>
        </View>
        {balance.grams !== null && (
          <Text variant="title" className="font-semibold tabular-nums">
            {balance.grams.toFixed(1)} g
          </Text>
        )}
      </Card>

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
            {invalid
              ? 'Enter 1.0 to 100.0 g with at most one decimal.'
              : state === 'armed' && armed !== undefined
                ? `Ready for ${(armed / 10).toFixed(1)} g. Place the cup on the scale without taring it, then press the dose key you want to program.`
                : 'BrewPilot stops the next dose key you press at this weight and saves its flow meter count.'}
          </Text>
          {state === 'armed' && balance.grams !== null && balance.grams <= 0.1 && (
            <Text variant="detail" tone="error">
              The scale reads {balance.grams.toFixed(1)} g, so a dose key will not start. Take everything
              off, zero the scale, then put the empty cup on without taring again.
            </Text>
          )}
          <Action
            primary
            label={state === 'armed' && armed === target ? 'Ready' : 'Use this weight'}
            off={sending || invalid || (state === 'armed' && armed === target)}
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
            {armed !== undefined
              ? `The shot stops at ${(armed / 10).toFixed(1)} g. Press STOP to cancel.`
              : 'Press STOP to cancel.'}
          </Text>
        </Card>
      )}

      {state === 'saved' && (
        <Card className="gap-2">
          <Text className="font-medium">Dose saved</Text>
          <Text variant="detail" tone="muted">
            The key now pours this amount with the flow meter, without the scale.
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
