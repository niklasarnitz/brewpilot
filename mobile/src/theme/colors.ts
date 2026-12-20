import { useMaterialColors } from '@expo/ui/jetpack-compose';

export function useColors() {
  const c = useMaterialColors();
  return {
    page: c.surface,
    card: c.surfaceContainer,
    text: c.onSurface,
    muted: c.onSurfaceVariant,
    placeholder: c.outline,
    accent: c.primary,
    line: c.outlineVariant,
    error: c.error,
    live: c.tertiary,
  };
}
