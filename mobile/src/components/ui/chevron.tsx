import { View } from 'react-native';

// Marks everything that opens another page. Drawn, because a symbol font grows with the system text size and gets cut off.
export function Chevron() {
  return <View className="mr-1 size-2 rotate-45 border-r-2 border-t-2 border-muted" />;
}
