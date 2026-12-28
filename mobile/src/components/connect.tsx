import { useCallback } from 'react';
import { Linking, Pressable, ScrollView, View } from 'react-native';
import Animated, { FadeIn, ZoomIn, useReducedMotion } from 'react-native-reanimated';
import { Steam } from '@/components/steam';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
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
  const last = !connection ? saved : undefined;
  const listed = scanning ? nearby : last ? remembered : [];
  // Also those out of range, so that one of two machines with the same name never stands there without its ID.
  const known = [...nearby, ...remembered];
  const others = listed.filter(({ id }) => id !== (first ?? last)?.id);
  const cards = others.map((machine) => <Other key={machine.id} machine={machine} known={known} setRequest={setRequest} />);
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
            onPress={connect}
            accessibilityRole="button"
            accessibilityLabel={scanning ? `Connect to ${label(found)}${sharesLabel(found, known) ? `, machine ${found.id}` : ''}` : undefined}
            className="size-56 items-center justify-center rounded-full active:opacity-70"
          >
            <Animated.View entering={ZoomIn.delay(280).duration(430)}>
              <View className="items-center gap-2">
                <Text variant="display" className="text-center" numberOfLines={2}>{label(found)}</Text>
                <Id machine={found} known={known} />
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
        {last && <Text>{label(last)}</Text>}
        {last && <Id machine={last} known={known} />}
      </View>
      <Notice message={notice} dismissLabel="Dismiss connection message" onDismiss={dismissNotice} />
      {notice.includes('Settings') && (
        <Action label="Open settings" run={openSettings} />
      )}
      <Notice message={installNotice} dismissLabel="Dismiss firmware update result" onDismiss={dismissInstallNotice} />
      {scanning && cards}
      <Action primary off={!restored} {...primaryAction()} />
      {last && (
        <View className="gap-2">
          <Action label="Search for other machines" run={search} />
          {cards}
        </View>
      )}
    </ScrollView>
  );
}

function Other({ machine, known, setRequest }: Readonly<{ machine: Machine; known: readonly Machine[] }> & Pick<Session, 'setRequest'>) {
  const connect = useCallback(() => setRequest(machine), [machine, setRequest]);
  return (
    <Card className="flex-row items-center gap-3">
      <View className="flex-1">
        <Text>{label(machine)}</Text>
        <Id machine={machine} known={known} />
      </View>
      <Action label="Connect" run={connect} />
    </Card>
  );
}

// Only where the name does not tell the machines apart.
function Id({ machine, known }: Readonly<{ machine: Machine; known: readonly Machine[] }>) {
  return sharesLabel(machine, known) && <Text selectable variant="caption" tone="muted">{machine.id}</Text>;
}
