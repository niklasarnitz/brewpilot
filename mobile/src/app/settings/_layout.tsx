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
      <Stack.Screen name="scale" options={{ title: 'Scale & doses' }} />
      <Stack.Screen name="program" options={{ title: 'Program by weight' }} />
      <Stack.Screen name="doses" options={{ title: 'Doses' }} />
      <Stack.Screen name="calibrate" options={{ title: 'Calibrate' }} />
      <Stack.Screen name="backflush" options={{ title: 'Auto backflush' }} />
      <Stack.Screen name="machine-doses" options={{ title: 'Doses & hot water' }} />
      <Stack.Screen name="scale-assignment" options={{ title: 'Scale assignment' }} />
      <Stack.Screen name="cleaning" options={{ title: 'Cleaning settings' }} />
      <Stack.Screen name="maintenance" options={{ title: 'Maintenance' }} />
      <Stack.Screen name="diagnostics" options={{ title: 'Diagnostics' }} />
      <Stack.Screen name="network" options={{ title: 'Wi-Fi & MQTT' }} />
      <Stack.Screen name="firmware" options={{ title: 'Firmware' }} />
    </Stack>
  );
}
