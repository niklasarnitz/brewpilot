import { Platform } from 'react-native';
import { SymbolView } from 'expo-symbols';
import { useColors } from '@/theme/colors';

// Marks everything that opens another page. Material symbols include a margin, SF symbols do not.
export function Chevron() {
  const c = useColors();
  return (
    <SymbolView
      name={{ ios: 'chevron.right', android: 'chevron_right', web: 'chevron_right' }}
      size={Platform.OS === 'ios' ? 13 : 22}
      tintColor={c.muted}
    />
  );
}
