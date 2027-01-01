import type { ComponentProps } from 'react';
import { View } from 'react-native';
import { Text } from '@/components/ui/text';
import { spokenDose } from '@/lib/doses';

const doseKeys = [0, 1, 2, 3];

// The four dose keys from left to right with one filled, or ∞ for Continuous. Nothing for an unknown key.
// Hidden from screen readers, so the text next to it has to name the key, see spokenDose.
export function KeySymbol({ button }: Readonly<{ button: number }>) {
  const continuous = button === 4 || button === 5;
  if (!continuous && !doseKeys.includes(button)) return null;
  return (
    <View aria-hidden className="w-10 flex-row justify-center gap-0.5">
      {continuous ? <Text maxFontSizeMultiplier={1.2} tone="accent">∞</Text> : doseKeys.map((key) => (
        <View key={key} className={`h-3.5 w-2 rounded-sm border ${key === button ? 'border-accent bg-accent' : 'border-muted'}`} />
      ))}
    </View>
  );
}

// A dose's name behind its key.
export function DoseName({ button, name, className, ...props }: ComponentProps<typeof Text> & Readonly<{ button: number; name: string }>) {
  return (
    <View className="shrink flex-row items-center gap-2">
      <KeySymbol button={button} />
      <Text accessibilityLabel={spokenDose(name, button)} className={`shrink ${className ?? ''}`} {...props}>{name}</Text>
    </View>
  );
}
