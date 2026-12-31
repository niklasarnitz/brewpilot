import { useCallback } from 'react';
import { Linking, Pressable, ScrollView, View } from 'react-native';
import Animated, { FadeIn, useReducedMotion, ZoomIn } from 'react-native-reanimated';
import { Steam } from '@/components/steam';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Column } from '@/components/ui/column';
import { Image } from '@/components/ui/image';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';
import { machineLabel as label, sharesLabel } from '@/lib/machine-identity';

type Machine = Session['remembered'][number];

const openSettings = () => { void Linking.openSettings(); };

export function Connect({ connection, setRequest, saved, remembered, restored, nearby, notice, installNotice,
  dismissNotice, dismissInstallNotice }: Readonly<Session>) {
  const reduced = useReducedMotion();
  const scanning = connection && 'scan' in connection;
  const first = scanning ? nearby[0] : undefined;
  const found = first ?? (connection && 'id' in connection ? connection : undefined);
  const last = connection ? undefined : saved;
  const saves = last ? remembered : [];
  const listed = scanning ? nearby : saves;
  // Also those out of range, so that one of two machines with the same name never stands there without its ID.
  const known = [...nearby, ...remembered];
  const others = listed.filter(({ id }) => id !== (first ?? last)?.id);
  const cards = others.map((machine) => <Other key={machine.id} known={known} machine={machine} setRequest={setRequest} />);
  const connect = useCallback(() => setRequest(found), [found, setRequest]);
  const reconnect = useCallback(() => setRequest(saved), [saved, setRequest]);
  const search = useCallback(() => setRequest({ scan: true }), [setRequest]);
  const stop = useCallback(() => setRequest(), [setRequest]);

  function connectionStatus() {
    if (!connection) return last ? 'Last connected' : 'Find your machine over Bluetooth.';
    if (!scanning) return 'Connecting…';
    if (!found) return 'Searching…';
    return `${nearby.length} ${nearby.length === 1 ? 'machine' : 'machines'} nearby`;
  }

  function primaryAction() {
    if (connection) return { label: scanning ? 'Stop search' : 'Cancel', run: stop };
    if (saved) return { label: 'Reconnect', run: reconnect };
    return { label: 'Search for machines', run: search };
  }

  return (
    <ScrollView contentContainerClassName="grow gap-4 p-6" keyboardShouldPersistTaps="handled">
      <View className="-mx-6 min-h-80 grow items-center justify-center overflow-hidden">
        {reduced ? (
          <Image
            className={found ? 'absolute inset-0 opacity-20' : 'absolute inset-0'}
            contentFit="contain"
            source={require('../../assets/steam.webp') as number}
          />
        ) : (
          <Steam active={!!connection} found={found?.id} />
        )}
        {found && (
          // While scanning, the whole centre of the ring connects to the machine.
          // A plain Pressable, not the native Action: a Compose Host under an
          // entering animation keeps a zero-width frame on Android, so taps missed it.
          <Pressable key={found.id}
            accessibilityLabel={scanning ? `Connect to ${label(found)}${sharesLabel(found, known) ? `, machine ${found.id}` : ''}` : undefined}
            accessibilityRole="button" className="size-56 items-center justify-center rounded-full active:opacity-70"
            disabled={!scanning} onPress={connect}>
            <Animated.View entering={ZoomIn.delay(280).duration(430)}>
              <View className="items-center gap-2">
                <Text className="text-center" numberOfLines={2} variant="display">{label(found)}</Text>
                <Id known={known} machine={found} />
                {scanning && (
                  <Animated.View entering={FadeIn.delay(540).duration(240)}>
                    <View className="mt-2 rounded-full border border-accent px-6 py-2">
                      <Text tone="accent" variant="headline">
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
        <Text accessibilityRole="header" className="text-white" variant="hero">
          BrewPilot
        </Text>
        <Text
          accessibilityLiveRegion="polite"
          className={last ? 'min-h-6' : 'min-h-12'}
          tone={connection ? 'text' : 'muted'}
        >
          {connectionStatus()}
        </Text>
        {last && <Text>{label(last)}</Text>}
        {last && <Id known={known} machine={last} />}
      </View>
      <Notice dismissLabel="Dismiss connection message" message={notice} onDismiss={dismissNotice} />
      {notice.includes('Settings') && (
        <Action label="Open settings" run={openSettings} />
      )}
      <Notice dismissLabel="Dismiss firmware update result" message={installNotice} onDismiss={dismissInstallNotice} />
      {scanning && <Column spacing="large">{cards}</Column>}
      <Action off={!restored} primary {...primaryAction()} />
      {last && (
        <View className="gap-2">
          <Action label="Search for other machines" run={search} />
          <Column spacing="small">{cards}</Column>
        </View>
      )}
    </ScrollView>
  );
}

function Other({ machine, known, setRequest }: Pick<Session, 'setRequest'> & Readonly<{ known: readonly Machine[]; machine: Machine }>) {
  const connect = useCallback(() => setRequest(machine), [machine, setRequest]);
  return (
    <Card className="flex-row items-center gap-3">
      <View className="flex-1">
        <Text>{label(machine)}</Text>
        <Id known={known} machine={machine} />
      </View>
      <Action label="Connect" run={connect} />
    </Card>
  );
}

// Only where the name does not tell the machines apart.
function Id({ machine, known }: Readonly<{ known: readonly Machine[]; machine: Machine }>) {
  return sharesLabel(machine, known) && <Text selectable tone="muted" variant="caption">{machine.id}</Text>;
}
