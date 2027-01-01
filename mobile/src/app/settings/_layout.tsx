import { Stack } from 'expo-router';
import { useStackOptions } from '@/hooks/use-stack-options';

// Links from other tabs open a page above the list, see LinkRow.
export const unstable_settings = { anchor: 'index' };

export default function SettingsLayout() {
  return (
    <Stack screenOptions={useStackOptions()}>
      <Stack.Screen name="index" options={{ headerShown: false }} />
      <Stack.Screen name="name" options={{ title: 'Machine name' }} />
      <Stack.Screen name="scale" options={{ title: 'Scale' }} />
      <Stack.Screen name="cleaning" options={{ title: 'Cleaning' }} />
      <Stack.Screen name="usage" options={{ title: 'Usage' }} />
      <Stack.Screen name="diagnostics" options={{ title: 'Diagnostics' }} />
      <Stack.Screen name="fault-totals" options={{ title: 'Fault totals' }} />
      <Stack.Screen name="logs" options={{ title: 'Live logs' }} />
      <Stack.Screen name="network" options={{ title: 'Wi-Fi & MQTT' }} />
      <Stack.Screen name="firmware" options={{ title: 'Firmware' }} />
    </Stack>
  );
}
