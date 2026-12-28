import { Stack } from 'expo-router';
import { useStackOptions } from '@/hooks/use-stack-options';

// A page opened by a link has the list below it.
export const unstable_settings = { anchor: 'index' };

export default function DosesLayout() {
  return (
    <Stack screenOptions={useStackOptions()}>
      <Stack.Screen name="index" options={{ headerShown: false }} />
      <Stack.Screen name="[key]" options={{ title: 'Dose' }} />
      <Stack.Screen name="hot-water" options={{ title: 'Hot water' }} />
      <Stack.Screen name="program" options={{ title: 'Program by weight' }} />
      <Stack.Screen name="mode" options={{ title: 'Dose mode' }} />
    </Stack>
  );
}
