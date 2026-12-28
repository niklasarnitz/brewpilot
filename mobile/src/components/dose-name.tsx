import type { ComponentProps } from 'react';
import { View } from 'react-native';
import { buttons } from '@/ble/protocol';
import { Text } from '@/components/ui/text';

const doseKeys = [0, 1, 2, 3];

// The four dose keys from left to right with one filled, or ∞ for Continuous. Nothing for an unknown key.
export function KeySymbol({ button, label }: Readonly<{ button: number; label?: string }>) {
  const continuous = button === 4 || button === 5;
  if (!continuous && !doseKeys.includes(button)) return null;
  return (
    <View accessible={!!label} accessibilityLabel={label} className="w-10 flex-row justify-center gap-0.5">
      {continuous ? <Text maxFontSizeMultiplier={1.2} tone="accent">∞</Text> : doseKeys.map((key) => (
        <View key={key} className={`h-3.5 w-2 rounded-sm border ${key === button ? 'border-accent bg-accent' : 'border-muted'}`} />
      ))}
    </View>
  );
}

// A dose's name behind its key. Screen readers get the key's label unless the name says it.
export function DoseName({ button, name, className, ...props }: ComponentProps<typeof Text> & Readonly<{ button: number; name: string }>) {
  const label = buttons[button];
  return (
    <View className="shrink flex-row items-center gap-2">
      <KeySymbol button={button} label={name.includes(label) ? undefined : label} />
      <Text className={`shrink ${className ?? ''}`} {...props}>{name}</Text>
    </View>
  );
}
