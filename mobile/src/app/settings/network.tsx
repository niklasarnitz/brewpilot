import { Host, Switch, type TextInputRef } from '@expo/ui';
import { useFocusEffect } from 'expo-router';
import { type ComponentProps, type PropsWithChildren, useCallback, useState } from 'react';
import { View } from 'react-native';
import {
  defaultMqttPort,
  matchingNetworkPasswords,
  mqttPortDraft,
  type NetworkMode,
  networkPayload,
  networkSettings,
} from '@/ble/protocol';
import { Action } from '@/components/ui/action';
import { BlockHint } from '@/components/ui/block-hint';
import { Card } from '@/components/ui/card';
import { NumberField, TextField } from '@/components/ui/field';
import { Notice } from '@/components/ui/notice';
import { Save } from '@/components/ui/save';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { type Session, useSession } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { isBusy, isProgramActive, writeBlock } from '@/lib/activities';
import { lostPasswords, type NetworkState, networkStates, networkStateText } from '@/lib/network';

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
  const { mqtt, connected } = useSession();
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
  const session = useSession();
  const { config, configFailed, reload } = mqtt;
  const stored = storedFields(config);
  // A blank port stands for the default one.
  const edits = useEdits(stored,
    (key, text) => key === 'port' ? text || defaultMqttPort(stored.mode as NetworkMode) : text, configFailed, passwordOwners);
  const { text, fill, discard } = edits;
  const mode = edits.text('mode') as NetworkMode;
  const [reveal, setReveal] = useState(false);
  const [status, setStatus] = useState<'reading' | 'saved' | 'saving' | 'writing'>();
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
    // The typed passwords are no longer needed: they are stored on the machine now.
    if (kind === 'saving' && !message) {
      fill('wifiPassword', '');
      fill('mqttPassword', '');
    }
    setStatus(kind === 'saving' && !message ? 'saved' : undefined);
    return !message;
  }, [fill, pending, send]);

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
          <Text tone="muted" variant="detail">
            Try again to edit the saved settings, or explicitly forget them to start over.
          </Text>
          <Action
            label={status === 'reading' ? 'Reading…' : 'Try again'}
            off={pending || !session.connected}
            primary={!changed}
            run={read}
          />
        </Card>
      )}
      <Panel hint="If this stays, check the network name and password. The network must use 2.4 GHz." state={states.wifi}
        title="Wi-Fi">
        {!configFailed && (
          <>
            <NetworkField key={edits.id('ssid')} label="Network name" {...input('ssid')} />
            <PasswordField id={edits.id('wifiPassword')} {...input('wifiPassword')} dropped={edits.dropped('wifiPassword')}
              empty="Empty for an open network" kept={kept.wifiPassword} lost={lost.wifiPassword} owner="Wi-Fi" reveal={reveal} />
          </>
        )}
      </Panel>
      <Panel hint="If this stays, check the broker, port and login, and that the broker is running." issue={mqtt.tlsIssue}
        state={states.mqtt} title="MQTT">
        {!configFailed && (
          <>
            <Toggle disabled={locked} label="Use MQTT" onValueChange={switchMqtt} value={mode !== 'wifi'} />
            {mode === 'wifi' && !!config?.port && <FieldNote message="Saving deletes the broker settings and login." />}
            {mode !== 'wifi' && (
              <>
                <Toggle disabled={locked} label="Require TLS" onValueChange={switchTls}
                  value={mode === 'tls'} />
                {mode === 'tls' ? (
                  <Text tone="muted" variant="detail">Needs a publicly trusted certificate that matches the broker name.</Text>
                ) : (
                  // Plain MQTT is legitimate on a home network; the red is about public networks.
                  <Text tone="error" variant="detail">
                    Fine on a trusted local network. Do not use with public networks or public MQTT
                    servers: the password and all data are sent unencrypted.
                  </Text>
                )}
                <NetworkField key={edits.id('host')} label="Broker" placeholder="Hostname or IPv4 address" {...input('host')} />
                {/* The default port depends on the mode, so the field remounts with it. */}
                <NetworkField key={`${mode}:${edits.id('port')}`} as={NumberField} label="Port" placeholder={defaultPort}
                  {...input('port')} />
                <NetworkField key={edits.id('username')} label="Username" placeholder="Optional" {...input('username')} />
                <PasswordField id={edits.id('mqttPassword')} {...input('mqttPassword')} dropped={edits.dropped('mqttPassword')}
                  empty={lost.mqttPassword ? '' : 'Optional'}
                  kept={kept.mqttPassword} lost={lost.mqttPassword} owner="MQTT" reveal={reveal} />
              </>
            )}
          </>
        )}
      </Panel>
      {!configFailed && (
        <Card>
          <Toggle label="Show passwords" onValueChange={setReveal} value={reveal} />
        </Card>
      )}
      <Save blocked={reason ?? (configFailed ? 'Could not read saved settings.' : undefined)} changed={changed} discard={discard}
        holding={writing} invalid={invalid} issue={issue} save={save} saved={status === 'saved'} saving={saving} />
      <BlockHint reason={reason} />
      {(configFailed || !!config?.ssid) && (
        <Card className="gap-1">
          <WriteAction
            confirm={{
              title: 'Forget network?',
              message: 'This deletes the Wi-Fi and MQTT settings with their passwords from the machine and turns both off.',
              label: 'Forget both',
            }}
            destructive label="Forget network" off={pending || !!reason} waiting="Forgetting…" write={forget} />
          <Text className="text-center" tone="muted" variant="detail">Deletes the Wi-Fi and MQTT settings</Text>
        </Card>
      )}
    </SettingsScroll>
  );
}

type InputProps = Omit<ComponentProps<typeof TextField>, 'label' | 'ref'> & Readonly<{
  focus: ReturnType<typeof createFocus>; name: Key; next?: Key;
}>;

function NetworkField({ as: Component = TextField, name, next, focus, ...props }: InputProps & Readonly<{ as?: typeof TextField; label: string }>) {
  const attach = useCallback((input: TextInputRef | null) => focus.attach(name, input), [focus, name]);
  const submit = useCallback(() => { if (next) focus.move(next); }, [focus, next]);
  return (
    <Component ref={attach} autoCapitalize="none" autoComplete="off" autoCorrect={false} onSubmitEditing={submit}
      returnKeyType={next ? 'next' : 'done'} {...props} />
  );
}

// An empty field keeps the stored password. Notes below say when it can't.
function PasswordField({ id, owner, empty, kept, dropped, lost, reveal, ...input }: InputProps & Readonly<{
  dropped: boolean; empty: string; id: string; kept?: boolean; lost?: string; owner: string; reveal: boolean;
}>) {
  return (
    <View className="gap-1">
      <NetworkField key={id} accessibilityLabel={`${owner} password`} label="Password"
        placeholder={kept ? 'Saved · type to replace' : empty} {...input} secureTextEntry={!reveal} />
      <FieldNote error message={dropped ? `The saved ${owner} settings changed, so the typed password was removed.` : undefined} />
      <FieldNote message={lost} />
    </View>
  );
}

// A part of the network settings with its own state. The hint only shows while it connects.
function Panel({ title, state, issue = '', hint, children }: PropsWithChildren<Readonly<{
  hint: string; issue?: string; state: NetworkState; title: string;
}>>) {
  const failed = state === 'error' ? 'error' : 'muted';
  return (
    <Card className="gap-3">
      <View className="flex-row flex-wrap items-center gap-x-3">
        <Text accessibilityRole="header" className="min-w-28 flex-1" variant="headline">{title}</Text>
        <Text accessibilityLabel={`${title}: ${networkStateText[state]}`} accessibilityLiveRegion="polite"
          tone={state === 'connected' ? 'live' : failed}>{networkStateText[state]}</Text>
      </View>
      <Notice message={issue} />
      {state === 'connecting' && <Text tone="muted" variant="detail">{hint}</Text>}
      {children}
    </Card>
  );
}

function Toggle(props: Readonly<{ disabled?: boolean; label: string; onValueChange: (on: boolean) => void; value: boolean }>) {
  return (
    <Host matchContents={{ vertical: true }} style={{ width: '100%' }}>
      <Switch {...props} />
    </Host>
  );
}

function FieldNote({ message, error = false }: Readonly<{ error?: boolean; message?: string }>) {
  if (!message) return null;
  return <Text accessibilityLiveRegion="polite" tone={error ? 'error' : 'muted'} variant="detail">{message}</Text>;
}

function checkedPayload(settings: Parameters<typeof networkPayload>[0]) {
  try {
    return { payload: networkPayload(settings) };
  } catch (error) {
    return { invalid: error instanceof Error ? error.message : 'Check the settings.' };
  }
}
