import '@/global.css';
import { useEffect, useState, useSyncExternalStore } from 'react';
import * as storage from 'expo-secure-store';
import { Platform, ScrollView, View } from 'react-native';
import { SafeAreaView } from 'react-native-safe-area-context';
import { NativeTabs } from 'expo-router/native-tabs';
import { DarkTheme, ThemeProvider } from 'expo-router/react-navigation';
import Animated, { FadeIn, FadeOutUp, useReducedMotion } from 'react-native-reanimated';
import { StatusBar } from 'expo-status-bar';
import { AppUpdate } from '@/components/app-update';
import { Connect } from '@/components/connect';
import { OutdatedFirmware } from '@/components/outdated-firmware';
import { Steam } from '@/components/steam';
import { Action } from '@/components/ui/action';
import { Image } from '@/components/ui/image';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { hasTwoGroups } from '@/ble/protocol';
import { Banner } from '@/components/machine/banner';
import { MachineContext, type Session } from '@/context/machine';
import { useFirmware } from '@/hooks/use-firmware';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { useMachine } from '@/hooks/use-machine';
import { useMachineCheck } from '@/hooks/use-machine-check';
import { useShotActivity } from '@/hooks/use-shot-activity';
import { isBusy } from '@/lib/activities';
import { isProgramShot } from '@/lib/program-progress';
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
          <Notice message={failed ? 'Could not save your acknowledgement. Please try again.' : ''} />
          <Action primary label="I understand" run={() => void acknowledge()} />
        </ScrollView>
      )}
    </SafeAreaView>
  );
}

function MachineApp() {
  const session = useMachine();
  const firmware = useFirmware(session.board);
  useShotActivity(
    session.live,
    !!session.snapshot?.meters,
    hasTwoGroups(session.snapshot),
    !!session.snapshot && !session.reconnecting,
    session.snapshot?.uptime,
  );
  const outdated = !!session.connection && !!session.board?.updateOnly;
  return (
    <ThemeProvider value={DarkTheme}>
      <SafeAreaView
        edges={session.snapshot ? ['top'] : ['top', 'bottom']}
        className={session.snapshot || outdated ? 'flex-1 bg-page' : 'flex-1 bg-black'}
      >
        <StatusBar style="light" />
        {Platform.OS === 'android' && (
          <AppUpdate hidden={!!session.updating || (!!session.snapshot && (isBusy(session) || !!session.notice || !!session.installNotice))} />
        )}
        {session.snapshot ? (
          <Animated.View key="monitor" entering={FadeIn.duration(260)} style={{ flex: 1 }}>
            <ConnectedMachine session={session} firmware={firmware} />
          </Animated.View>
        ) : outdated ? (
          <OutdatedFirmware session={session} firmware={firmware} />
        ) : (
          <Animated.View key="connect" exiting={FadeOutUp.duration(180)} style={{ flex: 1 }}>
            <Connect {...session} />
          </Animated.View>
        )}
      </SafeAreaView>
    </ThemeProvider>
  );
}

// Stays mounted while the app reconnects to the same machine, so the check keeps its last values.
function ConnectedMachine({ session, firmware }: Readonly<{ session: Session; firmware: ReturnType<typeof useFirmware> }>) {
  const check = useMachineCheck(session);
  return (
    <MachineContext value={{ ...session, firmware, check }}>
      <Banner />
      <Tabs hasLogs={session.hasLogs} programShot={isProgramShot(session.balance?.programState)}
        updateReady={!!firmware.release && !session.updating} />
    </MachineContext>
  );
}

function Tabs({ hasLogs, programShot, updateReady }: Readonly<{ hasLogs: boolean; programShot: boolean; updateReady: boolean }>) {
  const { accent } = useColors();
  // Unsaved input holds the tabs back. A tap on another one then only reports the press, and the guard asks.
  // A tap on the open tab again is never disabled, but must not close the page either.
  const held = useSyncExternalStore(leaveGuard.subscribe, leaveGuard.active);
  return (
    <NativeTabs
      tintColor={accent}
      screenListeners={({ route, navigation }) => ({
        tabPress: ({ data }) => {
          if (data.isPrevented) leaveGuard.leave(() => navigation.navigate(route.name));
        },
      })}
    >
      <NativeTabs.Trigger name="index" disabled={held}>
        <NativeTabs.Trigger.Icon sf="cup.and.saucer.fill" md="coffee" />
        <NativeTabs.Trigger.Label>Machine</NativeTabs.Trigger.Label>
      </NativeTabs.Trigger>
      {/* The native pop ignores usePreventRemove, so it is off while Program by weight holds its page. */}
      <NativeTabs.Trigger name="doses" disabled={held} disablePopToTop={held || programShot}>
        <NativeTabs.Trigger.Icon sf="drop.fill" md="water_drop" />
        <NativeTabs.Trigger.Label>Doses</NativeTabs.Trigger.Label>
      </NativeTabs.Trigger>
      <NativeTabs.Trigger name="history" disabled={held}>
        <NativeTabs.Trigger.Icon sf="clock.arrow.circlepath" md="history" />
        <NativeTabs.Trigger.Label>History</NativeTabs.Trigger.Label>
      </NativeTabs.Trigger>
      <NativeTabs.Trigger name="logs" hidden={!hasLogs} disabled={held}>
        <NativeTabs.Trigger.Icon sf="terminal.fill" md="terminal" />
        <NativeTabs.Trigger.Label>Logs</NativeTabs.Trigger.Label>
      </NativeTabs.Trigger>
      <NativeTabs.Trigger name="settings" disabled={held} disablePopToTop={held}>
        <NativeTabs.Trigger.Icon sf="gearshape.fill" md="settings" />
        <NativeTabs.Trigger.Label>Settings</NativeTabs.Trigger.Label>
        {updateReady && <NativeTabs.Trigger.Badge>1</NativeTabs.Trigger.Badge>}
      </NativeTabs.Trigger>
    </NativeTabs>
  );
}
