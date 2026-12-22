import { useState } from 'react';
import { Linking, Pressable, ScrollView, View } from 'react-native';
import Animated, { FadeIn, ZoomIn, useReducedMotion } from 'react-native-reanimated';
import { machineName } from '@/ble/protocol';
import { Steam } from '@/components/steam';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
import { Image } from '@/components/ui/image';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';
import { useColors } from '@/theme/colors';

const label = ({ name }: { name?: string }) => name ? machineName.exec(name)?.[1] ?? name : 'BrewPilot';

export function Connect({ connection, setRequest, saved, remembered, restored, nearby, notice, installNotice,
  dismissNotice, dismissInstallNotice, connectByIp, renewLan }: Readonly<Session>) {
  const reduced = useReducedMotion();
  const colors = useColors();
  const [manual, setManual] = useState<Session['saved']>();
  const [ip, setIp] = useState('');
  const scanning = connection && 'scan' in connection;
  const first = scanning ? nearby[0] : undefined;
  const found = first ?? (connection && 'id' in connection ? connection : undefined);
  const last = !connection ? saved : undefined;

  function chooseIp(machine: Session['saved']) {
    setIp('');
    setManual(machine);
  }

  function connectionStatus() {
    if (!connection) return last ? 'Last connected' : 'Find your machine over Bluetooth or local Wi-Fi.';
    if (!scanning) return 'Connecting…';
    if (!found) return 'Looking nearby…';
    return `${nearby.length} ${nearby.length === 1 ? 'machine' : 'machines'} nearby`;
  }

  function primaryAction() {
    if (connection) return { label: 'Cancel', run: () => setRequest() };
    if (saved) return { label: 'Reconnect', run: () => { setManual(undefined); setRequest(saved); } };
    return { label: 'Scan for machines', run: () => setRequest({ scan: true }) };
  }

  return (
    <ScrollView contentContainerClassName="grow gap-4 p-6" keyboardShouldPersistTaps="handled">
      <View className="-mx-6 min-h-80 grow items-center justify-center overflow-hidden">
        {reduced ? (
          <Image
            source={require('../../assets/steam.webp')}
            className={found ? 'absolute inset-0 opacity-20' : 'absolute inset-0'}
            contentFit="contain"
          />
        ) : (
          <Steam active={!!connection} found={found?.id} />
        )}
        {found && (
          // While scanning, the whole centre of the ring connects to the machine.
          // A plain Pressable, not the native Action: a Compose Host under an
          // entering animation keeps a zero-width frame on Android, so taps missed it.
          <Pressable
            key={found.id}
            disabled={!scanning}
            onPress={() => setRequest(found)}
            accessibilityRole="button"
            accessibilityLabel={scanning ? `Connect to ${label(found)}, machine ${found.id}` : undefined}
            className="size-56 items-center justify-center rounded-full active:opacity-70"
          >
            <Animated.View entering={ZoomIn.delay(280).duration(430)}>
              <View className="items-center gap-2">
                <Text variant="display" className="text-center" numberOfLines={2}>{label(found)}</Text>
                <Text selectable variant="detail">{found.id}</Text>
                {first && (
                  <Text variant="caption">{first.endpoints.map(({ transport }) => transport === 'lan' ? 'Wi-Fi' : 'Bluetooth').join(' · ')}</Text>
                )}
                {scanning && (
                  <Animated.View entering={FadeIn.delay(540).duration(240)}>
                    <View className="mt-2 rounded-full border border-accent px-6 py-2">
                      <Text variant="headline" tone="accent">
                        Connect
                      </Text>
                    </View>
                  </Animated.View>
                )}
              </View>
            </Animated.View>
          </Pressable>
        )}
      </View>
      <View className="mb-3.5 gap-2.5">
        <Text accessibilityRole="header" variant="hero" className="text-white">
          BrewPilot
        </Text>
        <Text
          accessibilityLiveRegion="polite"
          tone={connection ? 'text' : 'muted'}
          className={!last ? 'min-h-12' : 'min-h-6'}
        >
          {connectionStatus()}
        </Text>
        {last && <Text selectable>{label(last)} · {last.id}</Text>}
      </View>
      <Notice message={notice} dismissLabel="Dismiss connection message" onDismiss={dismissNotice} />
      {notice.includes('Settings') && (
        <Action label="Open settings" run={() => void Linking.openSettings()} />
      )}
      <Notice message={installNotice} dismissLabel="Dismiss firmware update result" onDismiss={dismissInstallNotice} />
      {scanning && nearby.slice(1).map((item) => (
        <Card key={item.id} className="flex-row items-center gap-3">
          <View className="flex-1">
            <Text>{label(item)}</Text>
            <Text selectable variant="caption" tone="muted">
              {item.id} · {item.endpoints.map(({ transport }) => transport === 'lan' ? 'Wi-Fi' : 'Bluetooth').join(' · ')}
            </Text>
          </View>
          <Action label="Connect" run={() => setRequest(item)} />
        </Card>
      ))}
      <Action primary off={!restored} {...primaryAction()} />
      {last && (
        <View className="gap-2">
          <Action label="Find another machine" run={() => { setManual(undefined); setRequest({ scan: true }); }} />
          <Action label={manual?.id === last.id ? 'Hide IP entry' : 'Connect by IP address'} run={() => chooseIp(manual?.id === last.id ? undefined : last)} />
          <Action label="Set up Wi-Fi access again" run={() => renewLan(last)} />
          {remembered.filter(({ id }) => id !== last.id).map((machine) => (
            <Card key={machine.id} className="gap-1">
              <Text>{label(machine)}</Text>
              <Text selectable variant="caption" tone="muted">{machine.id}</Text>
              <View className="flex-row flex-wrap gap-2">
                <Action label="Connect" run={() => setRequest(machine)} />
                <Action label="Use IP address" run={() => chooseIp(machine)} />
                <Action label="Set up Wi-Fi access again" run={() => renewLan(machine)} />
              </View>
            </Card>
          ))}
          {manual && (
            <Card className="gap-2">
              <Text variant="headline">Machine IP address</Text>
              <Text variant="detail" tone="muted">Use Wi-Fi to reconnect to {label(manual)} ({manual.id}). Bluetooth pairing is required once.</Text>
              <Field
                key={manual.id}
                accessibilityLabel="Machine IP address"
                className="px-3"
                keyboardType="url"
                placeholder="192.168.1.20"
                placeholderTextColor={colors.placeholder}
                defaultValue={ip}
                onChangeText={setIp}
              />
              <Action label="Connect over Wi-Fi" off={!ip.trim()} run={() => connectByIp(manual, ip)} />
            </Card>
          )}
        </View>
      )}
    </ScrollView>
  );
}
