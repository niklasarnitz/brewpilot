import { type ComponentProps, type ComponentType, type ReactNode, use, useCallback, useEffect, useMemo, useRef, useState } from 'react';
import { useFocusEffect } from 'expo-router';
import { machineCommands, type MachineCommands, MachineInputError } from '@/ble/machine-settings';
import { Action } from '@/components/ui/action';
import { BlockHint } from '@/components/ui/block-hint';
import { Notice } from '@/components/ui/notice';
import { Save } from '@/components/ui/save';
import { SettingsScroll } from '@/components/ui/settings-scroll';
import { MachineContext, supportsCommands } from '@/context/machine';
import { isBusy, isProgramActive, writeBlock } from '@/lib/activities';
import { PartlySaved } from '@/lib/doses';
import { MachineCommandRejected, UncertainMachineWrite } from '@/lib/machine-commands';

type Write = (commands: MachineCommands) => Promise<void>;

export type CommandForm<T> = Readonly<{
  data: T;
  commands: MachineCommands;
  blocked: boolean;
  // For actions that write at once. Both return true once the machine confirmed.
  run: (write: Write) => Promise<boolean>;
  // For input, together with the Save component.
  save: (write: Write) => Promise<boolean>;
  saver: Pick<ComponentProps<typeof Save>, 'blocked' | 'issue' | 'saving' | 'saved'>;
}>;

type PageProps<T> = Readonly<{
  load: (commands: MachineCommands) => Promise<T>;
  content: ComponentType<CommandForm<T>>;
  // What works without the machine, shown as long as nothing could be read.
  offline?: ReactNode;
  // Reads again when it changes.
  reloadOn?: number;
  // Without buttons, a busy machine does not matter.
  readOnly?: boolean;
}>;

export function CommandPage<T>(props: PageProps<T>) {
  const { machineId } = use(MachineContext)!;
  return <SelectedMachinePage key={machineId} {...props} />;
}

function writeIssue(error: unknown): string {
  if (error instanceof PartlySaved) return `${error.message} ${writeIssue(error.cause)}`;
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

function SelectedMachinePage<T>({ load, content: Content, offline, reloadOn, readOnly }: PageProps<T>) {
  const session = use(MachineContext)!;
  const online = supportsCommands(session) && !session.reconnecting;
  const request = online && session.machineId ? session.request : undefined;
  const commands = useMemo(() => request && machineCommands(request), [request]);
  const [loaded, setLoaded] = useState<{ commands: MachineCommands; data: T }>();
  const [status, setStatus] = useState<'reading' | 'writing' | 'saving' | 'saved'>();
  const [readFailed, setReadFailed] = useState(false);
  const [issue, setIssue] = useState<{ message: string; saving: boolean }>();
  const writeVersion = useRef(0);
  const operation = useRef<{ commands: MachineCommands; busy: boolean; data?: T }>(null);
  const store = useCallback((owner: NonNullable<typeof operation.current>, data: T) => {
    if (operation.current !== owner) return;
    owner.data = data;
    setLoaded({ commands: owner.commands, data });
  }, []);

  const refresh = useCallback(async () => {
    if (!commands || operation.current?.busy) return;
    const owner = { commands, busy: true };
    operation.current = owner;
    setStatus('reading');
    setReadFailed(false);
    try {
      store(owner, await load(commands));
    } catch {
      if (operation.current === owner) setReadFailed(true);
    }
    if (operation.current !== owner) return;
    owner.busy = false;
    setStatus(undefined);
  }, [commands, load, store]);
  useFocusEffect(useCallback(() => {
    void refresh();
    return () => {
      operation.current = null;
      setStatus(undefined);
    };
  }, [refresh]));
  // Only while the page is open. Opening it reads anyway.
  useEffect(() => {
    if (operation.current) void refresh();
  }, [refresh, reloadOn]);

  const reason = writeBlock({
    online: !!commands, updating: !!session.updating, busy: !readOnly && isBusy(session), programActive: !readOnly && isProgramActive(session),
    writing: status === 'writing', reading: status === 'reading',
  });
  const pending = status === 'reading' || status === 'writing' || status === 'saving';

  const { recheck } = session.check;
  const data = loaded?.data;
  // True once the machine confirmed the change and its values were read back.
  const write = useCallback(async (change: Write, saving: boolean) => {
    const owner = operation.current;
    if (reason) return false;
    // The page can read again while a question is open. What it asked about may have changed since.
    if (!owner || owner.busy || commands !== owner.commands || owner.data !== data) {
      setIssue({ message: 'This change was not sent. Check the current values and try again.', saving });
      return false;
    }
    owner.busy = true;
    const attempt = ++writeVersion.current;
    setStatus(saving ? 'saving' : 'writing');
    setIssue(undefined);
    let confirmed = true;
    try {
      await change(commands);
      recheck();
    } catch (error) {
      confirmed = false;
      // Keep the warning for this machine even if reconnecting replaces the request function.
      if (writeVersion.current === attempt) setIssue({ message: writeIssue(error), saving });
    }
    if (operation.current !== owner) return false;
    // Never replay a write. A read may reconcile after a reconnect.
    try {
      store(owner, await load(commands));
    } catch {
      confirmed = false;
      if (operation.current === owner) {
        owner.data = undefined;
        setReadFailed(true);
      }
    }
    if (operation.current !== owner) return false;
    owner.busy = false;
    setStatus(saving && confirmed ? 'saved' : undefined);
    return confirmed;
  }, [commands, data, load, reason, recheck, store]);
  const run = useCallback((change: Write) => write(change, false), [write]);
  const save = useCallback((change: Write) => write(change, true), [write]);

  const readIssue = loaded ? 'Could not confirm the current values.' : 'Could not read the machine.';
  return (
    <SettingsScroll form onRefresh={refresh}>
      <Notice message={issue && !issue.saving ? issue.message : ''} />
      {readFailed && !!commands && (
        <>
          <Notice message={readIssue} />
          <Action label="Try again" off={pending} run={refresh} />
        </>
      )}
      {/* Stays while reconnecting, so unsaved input is kept. */}
      {loaded && (
        <Content
          data={loaded.data}
          commands={loaded.commands}
          blocked={pending || readFailed || !!reason}
          run={run}
          saver={{
            blocked: reason ?? (readFailed ? readIssue : undefined),
            issue: issue?.saving ? issue.message : undefined,
            saving: status === 'saving',
            saved: status === 'saved',
          }}
          save={save}
        />
      )}
      {!loaded && (!commands || !!session.updating) && offline}
      <BlockHint reason={reason} />
    </SettingsScroll>
  );
}
