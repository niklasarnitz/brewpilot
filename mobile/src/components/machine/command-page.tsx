import { type ComponentType, use, useCallback, useMemo, useRef, useState } from 'react';
import { Alert, ScrollView, View } from 'react-native';
import { Host, Picker } from '@expo/ui';
import { useFocusEffect } from 'expo-router';
import { machineCommands, type MachineCommands, MachineInputError } from '@/ble/machine-settings';
import { Action } from '@/components/ui/action';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';
import { MachineContext, supportsCommands } from '@/context/machine';
import { isBusy } from '@/lib/activities';
import { MachineCommandRejected, UncertainMachineWrite } from '@/lib/machine-commands';

export type CommandForm<T> = Readonly<{
  data: T;
  blocked: boolean;
  readVersion: number;
  run: (write: (commands: MachineCommands) => Promise<void>) => void;
}>;

export const loadSettings = (commands: MachineCommands) => commands.settings();

type PageProps<T> = Readonly<{
  load: (commands: MachineCommands) => Promise<T>;
  content: ComponentType<CommandForm<T>>;
}>;

export function CommandPage<T>(props: PageProps<T>) {
  const { machineId } = use(MachineContext)!;
  return <SelectedMachinePage key={machineId} {...props} />;
}

function writeIssue(error: unknown) {
  if (error instanceof MachineInputError) return error.message;
  if (error instanceof UncertainMachineWrite)
    return 'The machine may have applied the change. Review its current values before trying again.';
  if (error instanceof MachineCommandRejected) {
    switch (error.result) {
      case 1: return 'The machine is busy. Wait until it is idle before trying again.';
      case 2: return 'The machine could not confirm the save. Review the current values before trying again.';
      case 3: return 'The machine rejected these values. Check the settings before trying again.';
      case 4: return 'The machine declined an out-of-date request. Review the current values before trying again.';
      case 5: return 'The machine reported a duplicate and did not confirm the change. Review the current values before trying again.';
    }
  }
  return 'Change not confirmed. Review the current values before trying again.';
}

function SelectedMachinePage<T>({ load, content: Content }: PageProps<T>) {
  const session = use(MachineContext)!;
  const online = !!session.transport && !session.reconnecting;
  const request = online && session.machineId && supportsCommands(session) ? session.request : undefined;
  const commands = useMemo(() => request && machineCommands(request), [request]);
  const [loaded, setLoaded] = useState<{ commands: MachineCommands; data: T; version: number }>();
  const [pending, setPending] = useState(false);
  const [error, setError] = useState('');
  const [issue, setIssue] = useState('');
  const writeVersion = useRef(0);
  const operation = useRef<{ commands: MachineCommands; busy: boolean; data?: T }>(null);
  const version = useRef(0);
  const store = useCallback((owner: NonNullable<typeof operation.current>, data: T) => {
    if (operation.current !== owner) return;
    owner.data = data;
    setLoaded({ commands: owner.commands, data, version: ++version.current });
  }, []);

  const refresh = useCallback(() => {
    if (!commands) return;
    const owner = { commands, busy: true };
    operation.current = owner;
    setPending(true);
    setError('');
    void load(commands).then(
      (data) => store(owner, data),
      () => { if (operation.current === owner) { setLoaded(undefined); setError('Could not read the machine. Try refreshing.'); } },
    ).finally(() => {
      if (operation.current !== owner) return;
      owner.busy = false;
      setPending(false);
    });
  }, [commands, load, store]);
  useFocusEffect(useCallback(() => {
    refresh();
    return () => { operation.current = null; };
  }, [refresh]));

  const busy = isBusy(session);

  async function write(change: (commands: MachineCommands) => Promise<void>) {
    const owner = operation.current;
    if (busy || !owner || owner.busy || commands !== owner.commands || owner.data !== loaded?.data) return;
    owner.busy = true;
    const attempt = ++writeVersion.current;
    setPending(true);
    setError('');
    setIssue('');
    let readBack = true;
    try {
      await change(commands);
    } catch (error) {
      readBack = !(error instanceof MachineInputError);
      // Keep the warning for this machine even if reconnecting replaces the request function.
      if (writeVersion.current === attempt) setIssue(writeIssue(error));
    }
    if (operation.current !== owner) return;
    // Never replay a write. A read may reconcile through the fallback transport.
    try {
      if (readBack) store(owner, await load(commands));
    } catch {
      if (operation.current === owner) {
        owner.data = undefined;
        setLoaded(undefined);
        setError('Could not confirm current values. Refresh before making another change.');
      }
    } finally {
      if (operation.current === owner) {
        owner.busy = false;
        setPending(false);
      }
    }
  }

  const ready = loaded && loaded.commands === commands;
  return (
    <ScrollView
      contentInsetAdjustmentBehavior="automatic"
      automaticallyAdjustKeyboardInsets
      keyboardDismissMode="on-drag"
      keyboardShouldPersistTaps="handled"
      contentContainerClassName="gap-4 px-4 py-4 ios:px-5"
    >
      {!!issue && <Text accessibilityRole="alert" tone="error">{issue}</Text>}
      {!!error && <Text accessibilityRole="alert" tone="error">{error}</Text>}
      {commands ? (
        <>
          {ready && <Content data={loaded.data} readVersion={loaded.version} blocked={pending || busy} run={(change) => void write(change)} />}
          {pending && <Text variant="detail" tone="muted" accessibilityLiveRegion="polite">Reading machine values…</Text>}
          <Action label="Refresh" off={pending} run={refresh} />
        </>
      ) : <Text tone="muted">{online ? 'Machine commands are unavailable. Connect to a compatible machine.' : 'Waiting for the machine connection…'}</Text>}
    </ScrollView>
  );
}

export function confirmChange(title: string, message: string, label: string, run: () => void) {
  Alert.alert(title, message, [
    { text: 'Cancel', style: 'cancel' },
    { text: label, style: 'destructive', onPress: run },
  ]);
}

export function Choice({ label, options, value, onChange, blocked }: Readonly<{
  label: string; options: readonly string[]; value: number; onChange: (value: number) => void; blocked?: boolean;
}>) {
  return (
    <View className="flex-row flex-wrap items-center justify-between gap-2">
      <Text>{label}</Text>
      <Host matchContents>
        <Picker accessibilityLabel={label} selectedValue={value} enabled={!blocked} onValueChange={onChange}>
          {options.map((name, index) => <Picker.Item key={name} label={name} value={index} />)}
        </Picker>
      </Host>
    </View>
  );
}

export function NumberField({ label, initial, onChange, blocked, decimal }: Readonly<{
  label: string; initial: string; onChange: (value: string) => void; blocked: boolean; decimal?: boolean;
}>) {
  return (
    <View className="flex-row items-center gap-3">
      <Text className="flex-1">{label}</Text>
      <Field
        className="w-32" accessibilityLabel={label} textAlign="center" selectTextOnFocus
        keyboardType={decimal ? 'decimal-pad' : 'number-pad'} defaultValue={initial}
        onChangeText={onChange} editable={!blocked}
      />
    </View>
  );
}
