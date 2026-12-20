import { PlatformColor } from 'react-native';

export function useColors() {
  return {
    page: PlatformColor('systemGroupedBackground'),
    card: PlatformColor('secondarySystemGroupedBackground'),
    text: PlatformColor('label'),
    muted: PlatformColor('secondaryLabel'),
    placeholder: PlatformColor('placeholderText'),
    accent: PlatformColor('systemBlue'),
    line: PlatformColor('opaqueSeparator'),
    error: PlatformColor('systemRed'),
    live: PlatformColor('systemGreen'),
  };
}
