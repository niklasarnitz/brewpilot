import { useWindowDimensions } from 'react-native';

// With large system text, things that sit side by side stack instead.
export function useLargeText() {
  return useWindowDimensions().fontScale > 1.3;
}
