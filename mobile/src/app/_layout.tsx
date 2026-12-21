import '@/global.css';
import { use, useEffect, useRef, useState } from 'react';
import * as storage from 'expo-secure-store';
import { Platform, ScrollView, View } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import { router } from 'expo-router';
import { NativeTabs } from 'expo-router/native-tabs';
import { DarkTheme, ThemeProvider } from 'expo-router/react-navigation';
import Animated, { FadeIn, FadeOutUp, useReducedMotion } from 'react-native-reanimated';
import { StatusBar } from 'expo-status-bar';
import { AppUpdate } from '@/components/app-update';
import { Connect } from '@/components/connect';
import { Steam } from '@/components/steam';
import { Action } from '@/components/ui/action';
import { Image } from '@/components/ui/image';
import { Text } from '@/components/ui/text';
import { Banner } from '@/components/machine/banner';
import { DiagnosticAlerts } from '@/components/machine/diagnostic-alerts';
import { compatibility } from '@/ble/protocol';
import { MachineContext } from '@/context/machine';
import { useFirmware } from '@/hooks/use-firmware';
import { useLanFirmware } from '@/hooks/use-lan-firmware';
import { useMachine } from '@/hooks/use-machine';
import { useShotActivity } from '@/hooks/use-shot-activity';
import { isBusy } from '@/lib/activities';
import { useColors } from '@/theme/colors';
import { ThemeRoot } from '@/theme/theme-root';

export default function Layout() {
  return (
    <ThemeRoot>
      <App />
    </ThemeRoot>
  );
}

const safetyKey = 'safety-notice-v1';

function App() {
  const reduced = useReducedMotion();
  const [accepted, setAccepted] = useState<boolean>();
  const [failed, setFailed] = useState(false);
  useEffect(() => {
    storage.getItemAsync(safetyKey).then(
      (value) => setAccepted(value === 'yes'),
      () => setAccepted(false),
    );
  }, []);

  async function acknowledge() {
    try {
      await storage.setItemAsync(safetyKey, 'yes');
      setAccepted(true);
    } catch {
      setFailed(true);
    }
  }

  if (accepted) return <MachineApp />;
  return (
    <SafeAreaView className="flex-1 bg-black">
      <StatusBar style="light" />
      {accepted === false && (
        <ScrollView contentContainerClassName="grow gap-5 p-6">
          <View className="h-24 grow">
            {reduced ? (
              <Image
                source={require('../../assets/steam.webp')}
                contentFit="contain"
                className="absolute inset-0"
              />
            ) : (
              <Steam active={false} />
            )}
          </View>
          <Text accessibilityRole="header" variant="title">
            Before you use BrewPilot
          </Text>
          <Text className="font-semibold">
            Experimental hardware and software: use at your own risk.
          </Text>
          <Text>
            Espresso machines expose you to potentially lethal mains voltage, hot surfaces and
            pressurized steam.
          </Text>
          <Text>
            Only qualified personnel may install BrewPilot or modify the machine. Keep all
            independent safety devices operational.
          </Text>
          <Text variant="detail">
            BrewPilot is an independent open-source project. To the fullest extent permitted by law,
            the authors and contributors provide it without warranty and disclaim liability.
            Mandatory statutory rights remain unaffected.
          </Text>
          {failed && (
            <Text accessibilityRole="alert" tone="error">
              Could not save your acknowledgement. Please try again.
            </Text>
          )}
          <Action primary label="I understand" run={() => void acknowledge()} />
        </ScrollView>
      )}
    </SafeAreaView>
  );
}

function MachineApp() {
  const session = useMachine();
  const firmware = useFirmware(session.board);
  const lanFirmware = useLanFirmware(session.machineId, session.wifiFirmware,
    session.available.includes('ble') ? session.board : undefined,
    isBusy(session) || !session.snapshot || session.snapshot.uptime < 30 || !!session.wash?.saving);
  useShotActivity(
    session.live,
    !!session.snapshot?.meters,
    !!session.snapshot && !session.reconnecting,
    session.snapshot?.uptime,
  );
  const c = useColors();
  return (
    <ThemeProvider value={DarkTheme}>
      <SafeAreaView
        edges={session.snapshot ? ['top'] : ['top', 'bottom']}
        className={session.snapshot ? 'flex-1 bg-page' : 'flex-1 bg-black'}
      >
        <StatusBar style="light" />
        {Platform.OS === 'android' && (
          <AppUpdate hidden={!!session.snapshot && (isBusy(session) || !!session.notice)} />
        )}
        {session.snapshot ? (
          <Animated.View key="monitor" entering={FadeIn.duration(260)} style={{ flex: 1 }}>
            <MachineContext value={{ ...session, firmware, lanFirmware }}>
              <Banner />
              <DiagnosticAlerts />
              <FirmwarePrompt />
              <NativeTabs tintColor={c.accent}>
                <NativeTabs.Trigger name="index">
                  <NativeTabs.Trigger.Icon sf="cup.and.saucer.fill" md="coffee" />
                  <NativeTabs.Trigger.Label>Machine</NativeTabs.Trigger.Label>
                </NativeTabs.Trigger>
                <NativeTabs.Trigger name="history">
                  <NativeTabs.Trigger.Icon sf="clock.arrow.circlepath" md="history" />
                  <NativeTabs.Trigger.Label>History</NativeTabs.Trigger.Label>
                </NativeTabs.Trigger>
                <NativeTabs.Trigger name="logs" hidden={!session.hasLogs}>
                  <NativeTabs.Trigger.Icon sf="terminal.fill" md="terminal" />
                  <NativeTabs.Trigger.Label>Logs</NativeTabs.Trigger.Label>
                </NativeTabs.Trigger>
                <NativeTabs.Trigger name="settings">
                  <NativeTabs.Trigger.Icon sf="gearshape.fill" md="settings" />
                  <NativeTabs.Trigger.Label>Settings</NativeTabs.Trigger.Label>
                  {firmware.release && !session.updating && <NativeTabs.Trigger.Badge>1</NativeTabs.Trigger.Badge>}
                </NativeTabs.Trigger>
              </NativeTabs>
            </MachineContext>
          </Animated.View>
        ) : (
          <Animated.View key="connect" exiting={FadeOutUp.duration(180)} style={{ flex: 1 }}>
            <Connect {...session} />
          </Animated.View>
        )}
      </SafeAreaView>
    </ThemeProvider>
  );
}

// A machine on an older protocol opens the firmware update screen once per connection, with the
// latest matching release ready and nothing running. This component lives only while connected, so its ref resets.
function FirmwarePrompt() {
  const session = use(MachineContext)!;
  const { board, firmware } = session;
  const offered = useRef(false);
  const offer =
    !!board?.install &&
    compatibility(board.protocol) === 'machine-older' &&
    !!firmware.release &&
    !isBusy(session);
  useEffect(() => {
    if (!offer || offered.current) return;
    offered.current = true;
    router.push('/settings/firmware', { withAnchor: true });
  }, [offer]);
  return null;
}
