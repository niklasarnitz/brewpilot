import type { ReactNode } from 'react';
import { View } from 'react-native';
import { vars } from 'nativewind';
import { useColors } from '@/theme/colors';

// Material You colors change with the wallpaper, so the theme reads them at runtime (tailwind.config.js).
export function ThemeRoot({ children }: Readonly<{ children: ReactNode }>) {
  const c = useColors();
  return (
    <View
      className="flex-1"
      style={vars({
        '--color-page': c.page,
        '--color-card': c.card,
        '--color-text': c.text,
        '--color-muted': c.muted,
        '--color-accent': c.accent,
        '--color-line': c.line,
        '--color-error': c.error,
        '--color-live': c.live,
      })}
    >
      {children}
    </View>
  );
}
