import { type ComponentProps, type PropsWithChildren, use, useCallback, useState } from 'react';
import { View } from 'react-native';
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
    attach: (key: Key, input: TextInputRef | null) => { inputs.set(key, input); },
    move: (key: Key) => inputs.get(key)?.focus(),
  };
}

export default function NetworkSettings() {
  const { mqtt, connected } = use(MachineContext)!;
  const missing = mqtt === null
    ? 'Wi-Fi is not available on the machine right now. Restarting the machine may help.' : 'Reading network settings…';
  if (!mqtt) return (
    <SettingsScroll>
      <Text tone="muted">{connected ? missing : 'Waiting for the machine connection…'}</Text>
    </SettingsScroll>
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
  const { text, fill, discard } = edits;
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

  const changeMode = useCallback((next: NetworkMode) => {
    const old = text('mode') as NetworkMode;
    if (old !== 'wifi') fill('port', mqttPortDraft(text('port'), old));
    fill('mode', next);
  }, [fill, text]);

  // Switching MQTT off and on again must not change the stored transport, which would drop the password.
  const transport = stored.mode === 'plain' ? 'plain' : 'tls';
  const switchMqtt = useCallback((on: boolean) => changeMode(on ? transport : 'wifi'), [changeMode, transport]);
  const switchTls = useCallback((on: boolean) => changeMode(on ? 'tls' : 'plain'), [changeMode]);

  function input(key: Key) {
    return { name: key, next: visible[visible.indexOf(key) + 1], focus, ...edits.input(key), editable: !locked };
  }

  const read = useCallback(async () => {
    if (pending) return;
    setStatus('reading');
    setIssue('');
    await reload().catch(() => {});
    setStatus(undefined);
  }, [pending, reload]);

  const { save: send } = mqtt;
  const write = useCallback(async (bytes: Uint8Array, kind: 'saving' | 'writing') => {
    if (pending) return false;
    setIssue('');
    setStatus(kind);
    const message = await send(bytes);
    setIssue(message);
    setStatus(kind === 'saving' && !message ? 'saved' : undefined);
    return !message;
  }, [pending, send]);

  const save = useCallback(async () => !!payload && write(payload, 'saving'), [payload, write]);
  const forget = useCallback(() => leaveGuard.run(async () => {
    const done = await write(networkPayload(null), 'writing');
    if (done) discard();
    return done;
  }), [discard, write]);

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
            run={read}
          />
        </Card>
      )}
      <Panel title="Wi-Fi" state={states.wifi}
        hint="If this stays, check the network name and password. The network must use 2.4 GHz.">
        {!configFailed && (
          <>
            <NetworkField key={edits.id('ssid')} label="Network name" {...input('ssid')} />
            <PasswordField id={edits.id('wifiPassword')} {...input('wifiPassword')} owner="Wi-Fi" empty="Empty for an open network"
              kept={kept.wifiPassword} dropped={edits.dropped('wifiPassword')} lost={lost.wifiPassword} reveal={reveal} />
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
                  onValueChange={switchTls} />
                <Text variant="detail" tone="muted">
                  {mode === 'tls' ? 'Needs a publicly trusted certificate that matches the broker name.'
                    : 'Only for a trusted local network. Login and data are sent without encryption.'}
                </Text>
                <NetworkField key={edits.id('host')} label="Broker" placeholder="Hostname or IPv4 address" {...input('host')} />
                {/* The default port depends on the mode, so the field remounts with it. */}
                <NetworkField as={NumberField} key={`${mode}:${edits.id('port')}`} label="Port" placeholder={defaultPort} {...input('port')} />
                <NetworkField key={edits.id('username')} label="Username" placeholder="Optional" {...input('username')} />
                <PasswordField id={edits.id('mqttPassword')} {...input('mqttPassword')} owner="MQTT"
                  empty={lost.mqttPassword ? '' : 'Optional'}
                  kept={kept.mqttPassword} dropped={edits.dropped('mqttPassword')} lost={lost.mqttPassword} reveal={reveal} />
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
        issue={issue} saving={saving} holding={writing} saved={status === 'saved'} discard={discard} save={save} />
      <BlockHint reason={reason} />
      {(configFailed || !!config?.ssid) && (
        <Card className="gap-1">
          <WriteAction destructive label="Forget network" waiting="Forgetting…" off={pending || !!reason}
            confirm={{
              title: 'Forget network?',
              message: 'This deletes the Wi-Fi and MQTT settings with their passwords from the machine and turns both off.',
              label: 'Forget both',
            }}
            write={forget} />
          <Text variant="detail" tone="muted" className="text-center">Deletes the Wi-Fi and MQTT settings</Text>
        </Card>
      )}
    </SettingsScroll>
  );
}

type InputProps = Omit<ComponentProps<typeof TextField>, 'ref' | 'label'> & Readonly<{
  name: Key; next?: Key; focus: ReturnType<typeof createFocus>;
}>;

function NetworkField({ as: Component = TextField, name, next, focus, ...props }: InputProps & Readonly<{ as?: typeof TextField; label: string }>) {
  const attach = useCallback((input: TextInputRef | null) => focus.attach(name, input), [focus, name]);
  const submit = useCallback(() => { if (next) focus.move(next); }, [focus, next]);
  return (
    <Component ref={attach} autoComplete="off" autoCorrect={false} autoCapitalize="none" returnKeyType={next ? 'next' : 'done'}
      onSubmitEditing={submit} {...props} />
  );
}

// An empty field keeps the stored password. Notes below say when it can't.
function PasswordField({ id, owner, empty, kept, dropped, lost, reveal, ...input }: InputProps & Readonly<{
  id: string; owner: string; empty: string; kept?: boolean; dropped: boolean; lost?: string; reveal: boolean;
}>) {
  return (
    <View className="gap-1">
      <NetworkField key={id} label="Password" accessibilityLabel={`${owner} password`}
        placeholder={kept ? 'Saved · type to replace' : empty} {...input} secureTextEntry={!reveal} />
      <FieldNote error message={dropped ? `The saved ${owner} settings changed, so the typed password was removed.` : undefined} />
      <FieldNote message={lost} />
    </View>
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
