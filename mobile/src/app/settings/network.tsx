import { use, useRef, useState } from 'react';
import { Alert, ScrollView, View } from 'react-native';
import { Host, Switch, TextInput, type TextInputRef } from '@expo/ui';
import { Stack } from 'expo-router';
import { networkLinks, networkPayload, networkSettings } from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext, type Session } from '@/context/machine';
import { useLeaveGuard } from '@/hooks/use-leave-guard';
import { isBusy } from '@/lib/activities';
import { useColors } from '@/theme/colors';

type Mqtt = NonNullable<Session['mqtt']>;
const fields = [
  ['ssid', 'Wi-Fi name', 'Network SSID'],
  ['wifiPassword', 'Wi-Fi password', 'Blank for open networks'],
  ['host', 'MQTT broker', 'Hostname or IPv4 address'],
  ['port', 'Port', '1883'],
  ['username', 'MQTT username', 'Optional'],
  ['mqttPassword', 'MQTT password', 'Optional'],
] as const;
type Key = (typeof fields)[number][0];
type Secret = 'wifiPassword' | 'mqttPassword';

// The form remounts when the machine reports its saved settings, so they prefill it.
export default function NetworkSettings() {
  const { mqtt } = use(MachineContext)!;
  const { config, configFailed } = mqtt!;
  return <NetworkForm key={config ? JSON.stringify(config) : configFailed ? 'failed' : 'blank'} />;
}

function NetworkForm() {
  const session = use(MachineContext)!;
  const colors = useColors();
  const mqtt: Mqtt = session.mqtt!;
  const { config, configFailed } = mqtt;
  const busy = isBusy(session);
  const [initial] = useState<Record<Key, string>>({
    ssid: config?.ssid ?? '',
    wifiPassword: '',
    host: config?.host ?? '',
    port: config?.port ? String(config.port) : '1883',
    username: config?.username ?? '',
    mqttPassword: '',
  });
  const [draft, setDraft] = useState(initial);
  // A saved password stays unless the user types a new one or removes it. When the saved
  // settings could not be read, either password may exist, so both stay until removed.
  const held = {
    wifiPassword: config ? config.wifiPassword : configFailed,
    mqttPassword: config ? config.mqttPassword : configFailed,
  };
  const [kept, setKept] = useState<Record<Secret, boolean>>(held);
  const [retrying, setRetrying] = useState(false);
  const [reveal, setReveal] = useState(false);
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState('');
  const inputs = useRef<(TextInputRef | null)[]>([]);
  const removed = (held.wifiPassword && !kept.wifiPassword) || (held.mqttPassword && !kept.mqttPassword);
  const dirty = removed || fields.some(([key]) => draft[key] !== initial[key]);
  const leave = useLeaveGuard(dirty, saving);

  async function retry() {
    setRetrying(true);
    await mqtt.reload().catch(() => {});
    setRetrying(false);
  }
  async function send(settings: Parameters<typeof networkPayload>[0]) {
    let payload;
    try {
      payload = networkPayload(settings);
    } catch (e) {
      return setError(e instanceof Error ? e.message : 'Check the settings.');
    }
    setError('');
    setSaving(true);
    const message = await mqtt.save(payload);
    setSaving(false);
    if (!message) return leave();
    setError(message);
  }

  function forget() {
    Alert.alert(
      'Forget network?',
      'This turns off Wi-Fi and MQTT and erases the saved credentials from the machine.',
      [
        { text: 'Cancel', style: 'cancel' },
        { text: 'Turn off & forget', style: 'destructive', onPress: () => void send(null) },
      ],
    );
  }

  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      automaticallyAdjustKeyboardInsets
      keyboardDismissMode="on-drag"
      keyboardShouldPersistTaps="handled"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      <Stack.Screen options={{ headerBackVisible: !saving, gestureEnabled: !saving }} />
      <Card className="flex-row items-center justify-between gap-3">
        <Text className="font-medium">Status</Text>
        <Text tone={mqtt.link === 3 ? 'live' : 'muted'}>
          {mqtt.link === null ? 'Unavailable' : networkLinks[mqtt.link]}
        </Text>
      </Card>
      <Text variant="detail" tone="muted">
        {configFailed
          ? 'Saving replaces Wi-Fi and MQTT settings; only saved passwords stay.'
          : config
            ? 'Use a trusted local network: MQTT sends credentials and data without encryption.'
            : 'This firmware cannot show its saved settings, so saving replaces all of them. Use a trusted local network: MQTT sends credentials and data without encryption.'}
      </Text>
      {configFailed && (
        <Card className="gap-2">
          <Text accessibilityRole="alert" tone="error">
            Could not read saved settings
          </Text>
          <Text variant="detail" tone="muted">
            Saved passwords stay unless you replace or remove them; the MQTT password needs a
            username.
          </Text>
          <Action label={retrying ? 'Reading…' : 'Retry'} off={retrying || saving} run={() => void retry()} />
        </Card>
      )}
      <Card className="gap-3">
        {fields.map(([key, label, placeholder], i) => {
          const saved = (key === 'wifiPassword' || key === 'mqttPassword') && kept[key];
          return (
            <View key={key} className="gap-1">
              <View className="flex-row items-center justify-between gap-2">
                <Text variant="detail" tone="muted">
                  {label}
                </Text>
                {saved && !draft[key] && (
                  <Action
                    label="Remove"
                    off={saving}
                    run={() => setKept((old) => ({ ...old, [key]: false }))}
                  />
                )}
              </View>
              <View className="min-h-12 justify-center rounded-xl bg-page px-3">
                <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
                  <TextInput
                    ref={(input) => {
                      inputs.current[i] = input;
                    }}
                    accessibilityLabel={label}
                    placeholderTextColor={colors.placeholder}
                    placeholder={
                      saved
                        ? configFailed
                          ? 'Unchanged · type to replace'
                          : 'Saved · type to replace'
                        : placeholder
                    }
                    defaultValue={initial[key]}
                    autoComplete="off"
                    autoCorrect={false}
                    autoCapitalize="none"
                    keyboardType={key === 'port' ? 'number-pad' : 'default'}
                    secureTextEntry={!reveal && (key === 'wifiPassword' || key === 'mqttPassword')}
                    returnKeyType={i < fields.length - 1 ? 'next' : 'done'}
                    onSubmitEditing={() => inputs.current[i + 1]?.focus()}
                    editable={!saving}
                    onChangeText={(text) => setDraft((old) => ({ ...old, [key]: text }))}
                  />
                </Host>
              </View>
            </View>
          );
        })}
        <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
          <Switch label="Show passwords" value={reveal} onValueChange={setReveal} />
        </Host>
      </Card>
      {!!error && (
        <Text accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}
      <Action
        primary
        label={saving ? 'Saving…' : 'Save'}
        off={saving || busy || !draft.ssid || !dirty}
        run={() => void send(networkSettings(draft, kept))}
      />
      {busy && !saving && (
        <Text variant="detail" tone="muted" className="text-center">
          Saving is available when the machine is idle.
        </Text>
      )}
      {mqtt.link !== 0 && <Action label="Forget network…" off={saving || busy} run={forget} />}
    </ScrollView>
  );
}
