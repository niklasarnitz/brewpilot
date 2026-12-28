import { type ComponentProps, Fragment, use, useCallback, useRef, useState } from 'react';
import { ScrollView, View } from 'react-native';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Host, Switch, type TextInputRef } from '@expo/ui';
import { useFocusEffect } from 'expo-router';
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
import { BlockHint } from '@/components/ui/block-hint';
import { Card } from '@/components/ui/card';
import { NumberField, TextField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { Row } from '@/components/ui/row';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { MachineContext, type Session } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { isBusy, isProgramOpen, writeBlock } from '@/lib/activities';

type Mqtt = NonNullable<Session['mqtt']>;
const fields = [
  ['ssid', 'Wi-Fi name', 'Network SSID'],
  ['wifiPassword', 'Wi-Fi password', 'Blank for open networks'],
  ['host', 'MQTT broker', 'Hostname or IPv4 address'],
  ['port', 'Port', ''],
  ['username', 'MQTT username', 'Optional'],
  ['mqttPassword', 'MQTT password', 'Optional'],
] as const;
const plainHelp = 'Use a trusted local network. Plain MQTT sends credentials and data without encryption.';
const modeHelp: Record<NetworkMode, string> = {
  wifi: 'Wi-Fi only. The machine will not connect to a broker.',
  tls: 'Use a publicly trusted certificate that matches the broker hostname. Private CAs are not supported. TLS never falls back to plain MQTT.',
  plain: plainHelp,
};

const secretKeys = ['wifiPassword', 'mqttPassword'] as const;
// "Remove" next to a saved password. An empty password field alone keeps it.
const removedKey = { wifiPassword: 'wifiPasswordRemoved', mqttPassword: 'mqttPasswordRemoved' } as const;
const wifiKeys: readonly string[] = ['mode', 'ssid', 'wifiPassword', 'wifiPasswordRemoved'];
// A typed password must not end up with another network or broker.
const passwordOwners = { wifiPassword: ['ssid'], mqttPassword: ['mode', 'host', 'port', 'username'] } as const;

// Passwords are never read back, so they start empty.
function storedFields(config: Mqtt['config']) {
  const brokerMode = config?.tls ? 'tls' : 'plain';
  const mode: NetworkMode = config?.port ? brokerMode : 'wifi';
  return {
    mode: mode as string,
    ssid: config?.ssid ?? '',
    wifiPassword: '',
    wifiPasswordRemoved: '',
    host: config?.host ?? '',
    port: config?.port ? mqttPortDraft(String(config.port), mode) : '',
    username: config?.username ?? '',
    mqttPassword: '',
    mqttPasswordRemoved: '',
  };
}

export default function NetworkSettings() {
  const { mqtt } = use(MachineContext)!;
  if (!mqtt) return (
    <ScrollView contentInsetAdjustmentBehavior="automatic" contentContainerClassName="px-4 py-4 ios:px-5">
      <Text tone="muted">Connect over Bluetooth to view network settings.</Text>
    </ScrollView>
  );
  return <NetworkForm mqtt={mqtt} />;
}

function NetworkForm({ mqtt }: Readonly<{ mqtt: Mqtt }>) {
  const session = use(MachineContext)!;
  const { config, configFailed, reload } = mqtt;
  const stored = storedFields(config);
  // A blank port stands for the default one.
  const edits = useEdits(stored,
    (key, text) => key === 'port' ? text || defaultMqttPort(stored.mode as NetworkMode) : text, configFailed, passwordOwners);
  const mode = edits.text('mode') as NetworkMode;
  const [reveal, setReveal] = useState(false);
  const [status, setStatus] = useState<'reading' | 'writing' | 'saving' | 'saved'>();
  const [issue, setIssue] = useState('');
  const inputs = useRef<(TextInputRef | null)[]>([]);
  const saving = status === 'saving';
  const writing = status === 'writing';
  const locked = saving || writing;
  const pending = locked || status === 'reading';
  const reason = writeBlock({
    online: session.connected && !session.reconnecting, updating: !!session.updating, busy: isBusy(session),
    programOpen: isProgramOpen(session), writing, reading: status === 'reading',
  });
  const defaultPort = defaultMqttPort(mode);
  const draft = {
    mode, ssid: edits.text('ssid'), wifiPassword: edits.text('wifiPassword'), host: edits.text('host'),
    port: edits.text('port') || defaultPort, username: edits.text('username'), mqttPassword: edits.text('mqttPassword'),
  };
  const matching = matchingNetworkPasswords(draft, config);
  const kept = {
    wifiPassword: matching.wifiPassword && !edits.text('wifiPasswordRemoved'),
    mqttPassword: matching.mqttPassword && !edits.text('mqttPasswordRemoved'),
  };
  const visibleFields = mode === 'wifi' ? fields.slice(0, 2) : fields;
  // Without MQTT the broker fields are neither shown nor saved.
  const changed = edits.changed.some((key) => mode !== 'wifi' || wifiKeys.includes(key));
  const { payload, invalid } = checkedPayload(networkSettings(draft, kept));

  useFocusEffect(useCallback(() => () => setStatus((old) => old === 'saved' ? undefined : old), []));

  function changeMode(next: NetworkMode) {
    if (mode !== 'wifi') edits.fill('port', mqttPortDraft(edits.text('port'), mode));
    edits.fill('mode', next);
  }

  const read = useCallback(async () => {
    if (pending) return;
    setStatus('reading');
    setIssue('');
    await reload().catch(() => {});
    setStatus(undefined);
  }, [pending, reload]);

  async function write(bytes: Uint8Array, kind: 'saving' | 'writing') {
    if (pending) return false;
    setIssue('');
    setStatus(kind);
    const message = await mqtt.save(bytes);
    setIssue(message);
    setStatus(kind === 'saving' && !message ? 'saved' : undefined);
    return !message;
  }

  async function forget() {
    const done = await write(networkPayload(null), 'writing');
    if (done) edits.discard();
    return done;
  }

  return (
    <SettingsScroll form onRefresh={read}>
      <Card className="py-0.5">
        <Row label="Status" value={networkStatus(mqtt.link, config)} tone={mqtt.link === 3 ? 'live' : 'muted'} />
        {mqtt.tlsIssue && <View className="pb-3"><Notice message={mqtt.tlsIssue} /></View>}
      </Card>
      {configFailed ? (
        <Card className="gap-2">
          <Text accessibilityRole="alert" tone="error">
            Could not read saved settings
          </Text>
          <Text variant="detail" tone="muted">
            Try again to edit the saved settings, or explicitly forget them to start over.
          </Text>
          <Action
            primary={!changed}
            label={status === 'reading' ? 'Reading…' : 'Try again'}
            off={pending || !session.connected}
            run={() => void read()}
          />
        </Card>
      ) : (
        <>
          <Card className="gap-3">
            <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
              <Switch
                label="Use MQTT"
                value={mode !== 'wifi'}
                disabled={locked}
                onValueChange={(on) => changeMode(on ? 'tls' : 'wifi')}
              />
            </Host>
            {mode !== 'wifi' && (
              <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
                <Switch
                  label="Require TLS"
                  value={mode === 'tls'}
                  disabled={locked}
                  onValueChange={(on) => changeMode(on ? 'tls' : 'plain')}
                />
              </Host>
            )}
            <Text variant="detail" tone="muted">
              {modeHelp[mode]}
            </Text>
          </Card>
          <Card className="gap-3">
            {visibleFields.map(([key, label, placeholder], i) => {
              const secret = secretKeys.find((name) => name === key);
              const saved = !!secret && kept[secret];
              let hint = key === 'port' ? defaultPort : placeholder;
              if (saved) hint = 'Saved · type to replace';
              else if (secret && config?.[secret] && !matching[secret]) hint = 'Re-enter to use here';
              const input: Omit<ComponentProps<typeof TextField>, 'children'> = {
                ref: (value) => {
                  inputs.current[i] = value;
                },
                label,
                placeholder: hint,
                ...edits.input(key),
                autoComplete: 'off',
                autoCorrect: false,
                autoCapitalize: 'none',
                returnKeyType: i < visibleFields.length - 1 ? 'next' : 'done',
                onSubmitEditing: () => inputs.current[i + 1]?.focus(),
                editable: !locked,
              };
              // The default port depends on the mode, so the field remounts with it.
              if (key === 'port') return <NumberField key={`${mode}:${edits.id(key)}`} {...input} />;
              return (
                <Fragment key={edits.id(key)}>
                  <TextField {...input} secureTextEntry={!!secret && !reveal}>
                    {saved && !draft[secret] && (
                      <Action
                        destructive
                        label="Remove"
                        off={pending}
                        run={() => edits.fill(removedKey[secret], 'yes')}
                      />
                    )}
                  </TextField>
                  {edits.dropped(key) && (
                    <Text variant="detail" tone="error">
                      {key === 'wifiPassword' ? 'The saved network' : 'The saved MQTT connection'} changed, so the typed password was removed.
                    </Text>
                  )}
                </Fragment>
              );
            })}
            <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
              <Switch label="Show passwords" value={reveal} onValueChange={setReveal} />
            </Host>
          </Card>
        </>
      )}
      <Save changed={changed} invalid={invalid} blocked={reason ?? (configFailed ? 'Could not read saved settings.' : undefined)}
        issue={issue} saving={saving} holding={writing} saved={status === 'saved'} discard={edits.discard}
        save={async () => !!payload && write(payload, 'saving')} />
      <BlockHint reason={reason} />
      {(configFailed || config?.ssid || mqtt.link !== 0) && (
        <WriteAction destructive label="Forget network…" waiting="Forgetting…" off={pending || !!reason}
          confirm={{
            title: 'Forget network?',
            message: 'This turns off Wi-Fi and MQTT and erases the saved credentials from the machine.',
            label: 'Turn off & forget',
          }}
          write={() => leaveGuard.run(forget)} />
      )}
    </SettingsScroll>
  );
}

function checkedPayload(settings: Parameters<typeof networkPayload>[0]) {
  try {
    return { payload: networkPayload(settings) };
  } catch (e) {
    return { invalid: e instanceof Error ? e.message : 'Check the settings.' };
  }
}
