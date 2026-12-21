import { use, useRef, useState } from 'react';
import { Alert, ScrollView, View } from 'react-native';
import { Host, Switch, type TextInputRef } from '@expo/ui';
import { Stack } from 'expo-router';
import {
  defaultMqttPort,
  matchingNetworkPasswords,
  mqttPortDraft,
  networkPayload,
  networkSettings,
  networkStatus,
  type NetworkMode,
} from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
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
  ['port', 'Port', ''],
  ['username', 'MQTT username', 'Optional'],
  ['mqttPassword', 'MQTT password', 'Optional'],
] as const;
type Key = (typeof fields)[number][0];
type Secret = 'wifiPassword' | 'mqttPassword';
const plainHelp = 'Use a trusted local network. Plain MQTT sends credentials and data without encryption.';
const modeHelp: Record<NetworkMode, string> = {
  wifi: 'Wi-Fi only. The machine will not connect to a broker.',
  tls: 'Use a publicly trusted certificate that matches the broker hostname. Private CAs are not supported. TLS never falls back to plain MQTT.',
  plain: plainHelp,
  legacy: plainHelp,
};

// The form remounts when the machine reports its saved settings, so they prefill it.
export default function NetworkSettings() {
  const { mqtt } = use(MachineContext)!;
  if (!mqtt) return (
    <ScrollView contentInsetAdjustmentBehavior="automatic" contentContainerClassName="px-4 py-4 ios:px-5">
      <Text tone="muted">Connect over Bluetooth to view network settings.</Text>
    </ScrollView>
  );
  const { config, configFailed } = mqtt;
  const emptyKey = configFailed ? 'failed' : 'blank';
  return <NetworkForm key={config ? JSON.stringify(config) : emptyKey} mqtt={mqtt} />;
}

function NetworkForm({ mqtt }: Readonly<{ mqtt: Mqtt }>) {
  const session = use(MachineContext)!;
  const colors = useColors();
  const { config, configFailed, networkModes } = mqtt;
  const busy = isBusy(session);
  const needsBluetooth = !session.available.includes('ble');
  const supportsModes = networkModes || config?.tls || (!!config?.ssid && !config.port);
  const legacyOff = !supportsModes && !config?.ssid && !configFailed && mqtt.link === 0;
  const brokerMode = config?.tls ? 'tls' : 'plain';
  const configuredMode = config?.port ? brokerMode : 'wifi';
  const initialMode = supportsModes ? configuredMode : 'legacy';
  const [mode, setMode] = useState<NetworkMode>(initialMode);
  const [initial] = useState<Record<Key, string>>({
    ssid: config?.ssid ?? '',
    wifiPassword: '',
    host: config?.host ?? '',
    port: config?.port ? mqttPortDraft(String(config.port), initialMode) : '',
    username: config?.username ?? '',
    mqttPassword: '',
  });
  const [draft, setDraft] = useState(initial);
  const [removed, setRemoved] = useState<Record<Secret, boolean>>({
    wifiPassword: false,
    mqttPassword: false,
  });
  const [retrying, setRetrying] = useState(false);
  const [reveal, setReveal] = useState(false);
  const [saving, setSaving] = useState(false);
  const [error, setError] = useState('');
  const inputs = useRef<(TextInputRef | null)[]>([]);
  const defaultPort = defaultMqttPort(mode);
  const settings = { ...draft, mode, port: draft.port || defaultPort };
  const matching = matchingNetworkPasswords(settings, config);
  const kept = {
    wifiPassword: matching.wifiPassword && !removed.wifiPassword,
    mqttPassword: matching.mqttPassword && !removed.mqttPassword,
  };
  const visibleFields = mode === 'wifi' ? fields.slice(0, 2) : fields;
  const dirty =
    mode !== initialMode ||
    Object.values(removed).some(Boolean) ||
    visibleFields.some(([key]) => draft[key] !== initial[key]);
  const leave = useLeaveGuard(dirty, saving);

  function changeMode(next: NetworkMode) {
    if (mode !== 'wifi') setDraft((old) => ({ ...old, port: mqttPortDraft(old.port, mode) }));
    setMode(next);
  }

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
      <Card className="gap-2">
        <View className="flex-row items-center justify-between gap-3">
          <Text className="font-medium">Status</Text>
          <Text tone={mqtt.link === 3 ? 'live' : 'muted'}>{networkStatus(mqtt.link, config)}</Text>
        </View>
        {mqtt.tlsIssue && (
          <Text variant="detail" tone="error" accessibilityRole="alert" selectable>
            {mqtt.tlsIssue}
          </Text>
        )}
      </Card>
      {needsBluetooth && <Text tone="muted">Reconnect over Bluetooth to save network settings.</Text>}
      {configFailed ? (
        <Card className="gap-2">
          <Text accessibilityRole="alert" tone="error">
            Could not read saved settings
          </Text>
          <Text variant="detail" tone="muted">
            Retry to edit the saved settings, or explicitly forget them to start over.
          </Text>
          <Action
            label={retrying ? 'Reading…' : 'Retry'}
            off={retrying || saving || needsBluetooth}
            run={() => void retry()}
          />
        </Card>
      ) : (
        <>
          {supportsModes && (
            <Card className="gap-3">
              <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
                <Switch
                  label="Use MQTT"
                  value={mode !== 'wifi'}
                  disabled={saving}
                  onValueChange={(on) => changeMode(on ? 'tls' : 'wifi')}
                />
              </Host>
              {mode !== 'wifi' && (
                <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
                  <Switch
                    label="Require TLS"
                    value={mode === 'tls'}
                    disabled={saving}
                    onValueChange={(on) => changeMode(on ? 'tls' : 'plain')}
                  />
                </Host>
              )}
              <Text variant="detail" tone="muted">
                {modeHelp[mode]}
              </Text>
            </Card>
          )}
          {!supportsModes && (
            <Text variant="detail" tone="muted">
              {plainHelp}
              {!config && !legacyOff && ' Saving replaces all network settings on this firmware.'}
            </Text>
          )}
          {legacyOff && (
            <Text variant="detail" tone="muted">
              If Wi-Fi worked before a downgrade, this firmware may not be able to read the saved settings.
              Reinstall compatible firmware to recover them before saving or forgetting the network here.
            </Text>
          )}
          <Card className="gap-3">
            {visibleFields.map(([key, label, placeholder], i) => {
              const secret = key === 'wifiPassword' || key === 'mqttPassword';
              const saved = secret && kept[key];
              let hint = key === 'port' ? defaultPort : placeholder;
              if (saved) hint = 'Saved · type to replace';
              else if (secret && config?.[key] && !matching[key]) hint = 'Re-enter to use here';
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
                        run={() => setRemoved((old) => ({ ...old, [key]: true }))}
                      />
                    )}
                  </View>
                  <Field
                    key={key === 'port' ? mode : key}
                    className="px-3"
                    ref={(input) => {
                      inputs.current[i] = input;
                    }}
                    accessibilityLabel={label}
                    placeholderTextColor={colors.placeholder}
                    placeholder={hint}
                    defaultValue={draft[key]}
                    autoComplete="off"
                    autoCorrect={false}
                    autoCapitalize="none"
                    keyboardType={key === 'port' ? 'number-pad' : 'default'}
                    secureTextEntry={!reveal && (key === 'wifiPassword' || key === 'mqttPassword')}
                    returnKeyType={i < visibleFields.length - 1 ? 'next' : 'done'}
                    onSubmitEditing={() => inputs.current[i + 1]?.focus()}
                    editable={!saving}
                    onChangeText={(text) => setDraft((old) => ({ ...old, [key]: text }))}
                  />
                </View>
              );
            })}
            <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
              <Switch label="Show passwords" value={reveal} onValueChange={setReveal} />
            </Host>
          </Card>
          <Action
            primary
            label={saving ? 'Saving…' : 'Save'}
            off={saving || busy || needsBluetooth || !draft.ssid || !dirty}
            run={() => void send(networkSettings(settings, kept))}
          />
        </>
      )}
      {!!error && (
        <Text accessibilityRole="alert" tone="error">
          {error}
        </Text>
      )}
      {busy && !saving && (
        <Text variant="detail" tone="muted" className="text-center">
          Saving is available when the machine is idle.
        </Text>
      )}
      {(configFailed || config?.ssid || mqtt.link !== 0 || legacyOff) && (
        <Action label="Forget network…" off={saving || busy || needsBluetooth} run={forget} />
      )}
    </ScrollView>
  );
}
