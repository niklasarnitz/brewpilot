import { Linking, ScrollView, View } from 'react-native';
import Animated, { FadeIn, ZoomIn, useReducedMotion } from 'react-native-reanimated';
import { machineName } from '@/ble/protocol';
import { Steam } from '@/components/steam';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Image } from '@/components/ui/image';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';

const model = (name: string) => machineName.exec(name)?.[1] ?? name;

export function Connect({ request, setRequest, saved, nearby, matched, notice }: Readonly<Session>) {
  const reduced = useReducedMotion();
  const scanning = request && 'scan' in request;
  const found = matched ?? nearby[0]?.name;
  const name = scanning ? null : request?.name ?? saved;
  const hideSaved = !!request && name !== saved;

  function connectionStatus() {
    if (!request) return name ? 'Last connected' : 'Connect via Bluetooth to see live activity and logs.';
    if (!scanning) return 'Connecting…';
    if (!found) return 'Looking nearby…';
    return `${nearby.length} ${nearby.length === 1 ? 'machine' : 'machines'} nearby`;
  }

  function primaryAction() {
    if (request) return { label: 'Cancel', run: () => setRequest(undefined) };
    if (saved) return { label: 'Reconnect', run: () => setRequest({ name: saved }) };
    return { label: 'Scan for machines', run: () => setRequest({ scan: true }) };
  }

  return (
    <ScrollView contentContainerClassName="grow gap-4 p-6">
      <View className="-mx-6 min-h-80 grow items-center justify-center overflow-hidden">
        {reduced ? (
          <Image
            source={require('../../assets/steam.webp')}
            className={found ? 'absolute inset-0 opacity-20' : 'absolute inset-0'}
            contentFit="contain"
          />
        ) : (
          <Steam active={!!request} found={found} />
        )}
        {found && (
          <Animated.View
            key={found}
            entering={ZoomIn.delay(280).duration(430)}
            style={{ alignItems: 'center', gap: 8 }}
          >
            <Text variant="display">{model(found)}</Text>
            <Text variant="detail" className="mb-1">
              {found.slice(-12)}
            </Text>
            {scanning && (
              <Animated.View entering={FadeIn.delay(540).duration(240)}>
                <Action label="Connect" run={() => setRequest(nearby[0])} />
              </Animated.View>
            )}
          </Animated.View>
        )}
      </View>
      <View className="mb-3.5 gap-2.5">
        <Text accessibilityRole="header" variant="hero" className="text-white">
          BrewPilot
        </Text>
        <Text
          accessibilityLiveRegion="polite"
          tone={request ? 'text' : 'muted'}
          className={!saved && !name ? 'min-h-12' : 'min-h-6'}
        >
          {connectionStatus()}
        </Text>
        {/* Keep the canvas centred while scanning for a different machine. */}
        {(name || saved) && (
          <Text selectable={!!name} aria-hidden={!name} className={name ? '' : 'opacity-0'}>
            {name ?? saved}
          </Text>
        )}
      </View>
      {notice && (
        <Text selectable accessibilityRole="alert" tone="error" className="text-center">
          {notice}
        </Text>
      )}
      {notice.includes('Settings') && (
        <Action label="Open settings" run={() => void Linking.openSettings()} />
      )}
      {nearby.slice(1).map((item) => (
        <Card key={item.name} className="flex-row items-center gap-3">
          <View className="flex-1">
            <Text>{model(item.name)}</Text>
            <Text selectable variant="caption" tone="muted">
              {item.name.slice(-12)}
            </Text>
          </View>
          <Action label="Connect" run={() => setRequest(item)} />
        </Card>
      ))}
      <Action primary {...primaryAction()} />
      {saved && (
        <View
          aria-hidden={hideSaved}
          pointerEvents={hideSaved ? 'none' : 'auto'}
          className={hideSaved ? 'opacity-0' : ''}
        >
          <Action label="Find another machine" run={() => setRequest({ scan: true })} />
        </View>
      )}
    </ScrollView>
  );
}
