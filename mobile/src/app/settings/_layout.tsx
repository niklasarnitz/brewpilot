import { Stack } from 'expo-router';
import { useColors } from '@/theme/colors';

export default function SettingsLayout() {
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
      <Stack.Screen name="program" options={{ title: 'Program by weight' }} />
      <Stack.Screen name="machine-doses" options={{ title: 'Doses & hot water' }} />
      <Stack.Screen name="scale" options={{ title: 'Scale' }} />
      <Stack.Screen name="cleaning" options={{ title: 'Cleaning' }} />
      <Stack.Screen name="usage" options={{ title: 'Usage' }} />
      <Stack.Screen name="diagnostics" options={{ title: 'Diagnostics' }} />
      <Stack.Screen name="network" options={{ title: 'Wi-Fi & MQTT' }} />
      <Stack.Screen name="firmware" options={{ title: 'Firmware' }} />
    </Stack>
  );
}
