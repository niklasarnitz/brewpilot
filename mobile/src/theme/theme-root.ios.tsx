import type { ReactNode } from 'react';

// iOS theme colors are system colors, resolved by tailwind.config.js.
export function ThemeRoot({ children }: { children: ReactNode }) {
  return children;
}
