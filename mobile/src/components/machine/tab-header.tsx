import { View } from 'react-native';
import { Text } from '@/components/ui/text';

export function TabHeader({ title }: Readonly<{ title: string }>) {
  return (
    <View className="pt-3">
      <Text accessibilityRole="header" variant="title">
        {title}
      </Text>
    </View>
  );
}
