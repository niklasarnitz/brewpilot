import { useCallback } from 'react';
import { Pressable } from 'react-native';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';

// Never asks, because reconnecting is one tap.
export function Disconnect({ setRequest, off = false }: Pick<Session, 'setRequest'> & Readonly<{ off?: boolean }>) {
  const disconnect = useCallback(() => setRequest(), [setRequest]);
  return (
    <Pressable
      accessibilityRole="button"
      accessibilityState={{ disabled: off }}
      disabled={off}
      onPress={disconnect}
      className={`min-h-14 items-center justify-center rounded-3xl bg-card px-4 active:opacity-60 ${off ? 'opacity-40' : ''}`}
    >
      <Text className="font-medium" tone="error">
        Disconnect
      </Text>
    </Pressable>
  );
}
