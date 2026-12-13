import { use, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { Host, Slider } from '@expo/ui';
import { Stack } from 'expo-router';
import { maxCycles } from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import { isBusy } from '@/lib/activities';

export default function BackflushSettings() {
  const session = use(MachineContext)!;
  const wash = session.wash!;
  const busy = isBusy(session);
  const [draft, setDraft] = useState<number>();
  if (draft === wash.count) setDraft(undefined);
  const count = draft ?? wash.count;
  const seconds = count * 15 - 5;
  useLeaveGuard(draft !== undefined, wash.saving);
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen options={{ headerBackVisible: !wash.saving, gestureEnabled: !wash.saving }} />
      <Card className="gap-3">
        <View className="flex-row items-center justify-between gap-3">
          <Text className="font-medium">Wash cycles</Text>
          <Text tone="accent">
            {count} {count === 1 ? 'cycle' : 'cycles'}
          </Text>
        </View>
        <Host style={{ width: '100%', height: 44 }}>
          <Slider
            min={1}
            max={maxCycles}
            step={1}
            value={count}
            onValueChange={setDraft}
            disabled={busy || wash.saving}
          />
        </Host>
        <Text variant="detail" tone="muted">
          {Math.floor(seconds / 60)}:{String(seconds % 60).padStart(2, '0')} total · 10s wash, 5s
          between cycles
        </Text>
      </Card>
      {!!wash.error && (
        <Text accessibilityRole="alert" tone="error">
          {wash.error}
        </Text>
      )}
      <Action
        primary
        label={wash.saving ? 'Saving…' : 'Save'}
        off={wash.saving || busy || draft === undefined}
        run={() => void wash.save(count)}
      />
      {busy && !wash.saving && (
        <Text variant="detail" tone="muted" className="text-center">
          Changes are available when the machine is idle.
        </Text>
      )}
    </ScrollView>
  );
}
