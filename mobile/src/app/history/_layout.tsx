import { Stack } from 'expo-router';
import { useStackOptions } from '@/hooks/use-stack-options';

export default function HistoryLayout() {
  return (
    <Stack screenOptions={useStackOptions()}>
      <Stack.Screen name="index" options={{ headerShown: false }} />
      <Stack.Screen name="[key]" options={{ title: 'Shot' }} />
    </Stack>
  );
}
