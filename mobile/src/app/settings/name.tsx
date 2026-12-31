import { useCallback } from 'react';
import { type MachineCommands, validName } from '@/ble/machine-settings';
import { type CommandForm, CommandPage } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { TextField } from '@/components/ui/field';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { useSession } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { ownName } from '@/lib/machine-identity';

export default function MachineName() {
  const { nameRead } = useSession();
  const load = useCallback(async (commands: MachineCommands) => nameRead(await commands.machineName()), [nameRead]);
  return <CommandPage content={NameContent} load={load} />;
}

function NameContent({ save: write, saver }: CommandForm<void>) {
  // From the session, where every read of the name ends up.
  const { saved, snapshot } = useSession();
  const id = saved?.id ?? '';
  const parse = useCallback((_: 'name', text: string) => {
    const name = text.trim();
    return validName(name) ? ownName({ id, name }) : undefined;
  }, [id]);
  const edits = useEdits({ name: ownName({ id, name: saved?.name }) }, parse);
  const name = parse('name', edits.text('name'));

  const save = useCallback(() => write(async (commands) => {
    if (name !== undefined) await commands.setMachineName(name);
  }), [name, write]);

  return (
    <>
      <Card className="gap-3">
        <TextField key={edits.id('name')} label="Name" placeholder={snapshot?.model} {...edits.input('name')} editable={!saver.saving} />
        <Text tone={edits.valid ? 'muted' : 'error'} variant="detail">
          Up to 32 UTF-8 bytes. Leave blank to use {snapshot?.model}. Also changes the name in Home Assistant.
        </Text>
      </Card>
      <Save {...saver} changed={edits.changed.length > 0} discard={edits.discard}
        invalid={edits.valid ? undefined : 'The name is not valid.'} save={save} />
    </>
  );
}
