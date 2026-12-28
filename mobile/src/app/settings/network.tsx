import { type PropsWithChildren, use, useCallback, useState } from 'react';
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
  type NetworkMode,
} from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { BlockHint } from '@/components/ui/block-hint';
import { Card } from '@/components/ui/card';
import { NumberField, TextField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { MachineContext, type Session } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { isBusy, isProgramActive, writeBlock } from '@/lib/activities';
import { lostPasswords, networkStates, networkStateText, type NetworkState } from '@/lib/network';

type Mqtt = NonNullable<Session['mqtt']>;
type Key = keyof ReturnType<typeof storedFields>;

const wifiKeys: readonly Key[] = ['ssid', 'wifiPassword'];
const brokerKeys: readonly Key[] = ['host', 'port', 'username', 'mqttPassword'];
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
    host: config?.host ?? '',
    port: config?.port ? mqttPortDraft(String(config.port), mode) : '',
    username: config?.username ?? '',
    mqttPassword: '',
  };
}

// The keyboard's Next key moves through the visible fields.
function createFocus() {
  const inputs = new Map<Key, TextInputRef | null>();
  return {
    attach: (key: Key) => (input: TextInputRef | null) => { inputs.set(key, input); },
    move: (key: Key) => inputs.get(key)?.focus(),
  };
}

export default function NetworkSettings() {
  const { mqtt, connected } = use(MachineContext)!;
  const missing = mqtt === null
    ? 'Wi-Fi is not available on the machine right now. Restarting the machine may help.' : 'Reading network settings…';
  if (!mqtt) return (
    <ScrollView contentInsetAdjustmentBehavior="automatic" contentContainerClassName="px-4 py-4 ios:px-5">
      <Text tone="muted">{connected ? missing : 'Waiting for the machine connection…'}</Text>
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
  const [focus] = useState(createFocus);
  const saving = status === 'saving';
  const writing = status === 'writing';
  const locked = saving || writing;
  const pending = locked || status === 'reading';
  const reason = writeBlock({
    online: session.connected && !session.reconnecting, updating: !!session.updating, busy: isBusy(session),
    programActive: isProgramActive(session), writing, reading: status === 'reading',
  });
  const defaultPort = defaultMqttPort(mode);
  const draft = {
    mode, ssid: edits.text('ssid'), wifiPassword: edits.text('wifiPassword'), host: edits.text('host'),
    port: edits.text('port') || defaultPort, username: edits.text('username'), mqttPassword: edits.text('mqttPassword'),
  };
  const kept = matchingNetworkPasswords(draft, config);
  const lost = lostPasswords(draft, config);
  const states = networkStates(mqtt);
  const visible = mode === 'wifi' ? wifiKeys : [...wifiKeys, ...brokerKeys];
  // Without MQTT the broker fields are neither shown nor saved.
  const changed = edits.changed.some((key) => key === 'mode' || visible.includes(key));
  const { payload, invalid } = checkedPayload(networkSettings(draft, kept));

  useFocusEffect(useCallback(() => () => setStatus((old) => old === 'saved' ? undefined : old), []));

  function changeMode(next: NetworkMode) {
    if (mode !== 'wifi') edits.fill('port', mqttPortDraft(edits.text('port'), mode));
    edits.fill('mode', next);
  }

  // Switching MQTT off and on again must not change the stored transport, which would drop the password.
  function switchMqtt(on: boolean) {
    const transport = stored.mode === 'plain' ? 'plain' : 'tls';
    changeMode(on ? transport : 'wifi');
  }

  function input(key: Key) {
    const next = visible[visible.indexOf(key) + 1];
    return {
      ref: focus.attach(key),
      ...edits.input(key),
      autoComplete: 'off',
      autoCorrect: false,
      autoCapitalize: 'none',
      returnKeyType: next ? 'next' : 'done',
      onSubmitEditing: () => { if (next) focus.move(next); },
      editable: !locked,
    } as const;
  }

  // An empty field keeps the stored password. Notes below say when it can't.
  function passwordField(key: 'wifiPassword' | 'mqttPassword', name: string, empty: string) {
    return (
      <View className="gap-1">
        <TextField key={edits.id(key)} label="Password" accessibilityLabel={`${name} password`}
          placeholder={kept[key] ? 'Saved · type to replace' : empty} {...input(key)} secureTextEntry={!reveal} />
        <FieldNote error message={edits.dropped(key) ? `The saved ${name} settings changed, so the typed password was removed.` : undefined} />
        <FieldNote message={lost[key]} />
      </View>
    );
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
      {configFailed && (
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
      )}
      <Panel title="Wi-Fi" state={states.wifi}
        hint="If this stays, check the network name and password. The network must use 2.4 GHz.">
        {!configFailed && (
          <>
            <TextField key={edits.id('ssid')} label="Network name" {...input('ssid')} />
            {passwordField('wifiPassword', 'Wi-Fi', 'Empty for an open network')}
          </>
        )}
      </Panel>
      <Panel title="MQTT" state={states.mqtt} issue={mqtt.tlsIssue}
        hint="If this stays, check the broker, port and login, and that the broker is running.">
        {!configFailed && (
          <>
            <Toggle label="Use MQTT" value={mode !== 'wifi'} disabled={locked} onValueChange={switchMqtt} />
            {mode === 'wifi' && !!config?.port && <FieldNote message="Saving deletes the broker settings and login." />}
            {mode !== 'wifi' && (
              <>
                <Toggle label="Require TLS" value={mode === 'tls'} disabled={locked}
                  onValueChange={(on) => changeMode(on ? 'tls' : 'plain')} />
                <Text variant="detail" tone="muted">
                  {mode === 'tls' ? 'Needs a publicly trusted certificate that matches the broker name.'
                    : 'Only for a trusted local network. Login and data are sent without encryption.'}
                </Text>
                <TextField key={edits.id('host')} label="Broker" placeholder="Hostname or IPv4 address" {...input('host')} />
                {/* The default port depends on the mode, so the field remounts with it. */}
                <NumberField key={`${mode}:${edits.id('port')}`} label="Port" placeholder={defaultPort} {...input('port')} />
                <TextField key={edits.id('username')} label="Username" placeholder="Optional" {...input('username')} />
                {passwordField('mqttPassword', 'MQTT', lost.mqttPassword ? '' : 'Optional')}
              </>
            )}
          </>
        )}
      </Panel>
      {!configFailed && (
        <Card>
          <Toggle label="Show passwords" value={reveal} onValueChange={setReveal} />
        </Card>
      )}
      <Save changed={changed} invalid={invalid} blocked={reason ?? (configFailed ? 'Could not read saved settings.' : undefined)}
        issue={issue} saving={saving} holding={writing} saved={status === 'saved'} discard={edits.discard}
        save={async () => !!payload && write(payload, 'saving')} />
      <BlockHint reason={reason} />
      {(configFailed || !!config?.ssid) && (
        <Card className="gap-1">
          <WriteAction destructive label="Forget network" waiting="Forgetting…" off={pending || !!reason}
            confirm={{
              title: 'Forget network?',
              message: 'This deletes the Wi-Fi and MQTT settings with their passwords from the machine and turns both off.',
              label: 'Forget both',
            }}
            write={() => leaveGuard.run(forget)} />
          <Text variant="detail" tone="muted" className="text-center">Deletes the Wi-Fi and MQTT settings</Text>
        </Card>
      )}
    </SettingsScroll>
  );
}

// A part of the network settings with its own state. The hint only shows while it connects.
function Panel({ title, state, issue = '', hint, children }: PropsWithChildren<Readonly<{
  title: string; state: NetworkState; issue?: string; hint: string;
}>>) {
  const failed = state === 'error' ? 'error' : 'muted';
  return (
    <Card className="gap-3">
      <View className="flex-row flex-wrap items-center gap-x-3">
        <Text accessibilityRole="header" variant="headline" className="min-w-28 flex-1">{title}</Text>
        <Text tone={state === 'connected' ? 'live' : failed} accessibilityLiveRegion="polite"
          accessibilityLabel={`${title}: ${networkStateText[state]}`}>{networkStateText[state]}</Text>
      </View>
      <Notice message={issue} />
      {state === 'connecting' && <Text variant="detail" tone="muted">{hint}</Text>}
      {children}
    </Card>
  );
}

function Toggle(props: Readonly<{ label: string; value: boolean; disabled?: boolean; onValueChange: (on: boolean) => void }>) {
  return (
    <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
      <Switch {...props} />
    </Host>
  );
}

function FieldNote({ message, error = false }: Readonly<{ message?: string; error?: boolean }>) {
  if (!message) return null;
  return <Text variant="detail" tone={error ? 'error' : 'muted'} accessibilityLiveRegion="polite">{message}</Text>;
}

function checkedPayload(settings: Parameters<typeof networkPayload>[0]) {
  try {
    return { payload: networkPayload(settings) };
  } catch (e) {
    return { invalid: e instanceof Error ? e.message : 'Check the settings.' };
  }
}
