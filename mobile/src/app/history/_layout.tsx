import { Stack } from 'expo-router';
import { useColors } from '@/theme/colors';

export default function HistoryLayout() {
  const c = useColors();
  return (
    <Stack
      screenOptions={{
        contentStyle: { backgroundColor: c.page },
        headerStyle: { backgroundColor: c.page },
        headerShadowVisible: false,
        headerBackButtonDisplayMode: 'minimal',
      }}
    >
      <Stack.Screen name="index" options={{ headerShown: false }} />
      <Stack.Screen name="archive" options={{ title: 'Earlier app history' }} />
      <Stack.Screen name="[key]" options={{ title: 'Shot' }} />
    </Stack>
  );
}
