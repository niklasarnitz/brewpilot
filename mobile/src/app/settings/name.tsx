import { use, useCallback } from 'react';
import { type MachineCommands, validName } from '@/ble/machine-settings';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { TextField } from '@/components/ui/field';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useEdits } from '@/hooks/use-edits';
import { ownName } from '@/lib/machine-identity';

function parse(_: 'name', text: string) {
  if (!validName(text)) return undefined;
  return text.trim() ? ownName(text) : '';
}

export default function MachineName() {
  const { nameRead } = use(MachineContext)!;
  const load = useCallback(async (commands: MachineCommands) => nameRead(await commands.machineName()), [nameRead]);
  return <CommandPage load={load} content={NameContent} />;
}

function NameContent({ save: write, saver }: CommandForm<void>) {
  // From the session, so that a change made elsewhere shows up here too.
  const { saved, snapshot } = use(MachineContext)!;
  const edits = useEdits({ name: ownName(saved?.name) }, parse);
  const name = parse('name', edits.text('name'));

  function save() {
    return write(async (commands) => {
      if (name !== undefined) await commands.setMachineName(name);
    });
  }

  return (
    <>
      <Card className="gap-3">
        <TextField key={edits.id('name')} label="Name" placeholder={snapshot?.model} {...edits.input('name')} editable={!saver.saving} />
        <Text variant="detail" tone={edits.valid ? 'muted' : 'error'}>
          Up to 32 UTF-8 bytes. Leave blank to use {snapshot?.model}. Also changes the name in Home Assistant.
        </Text>
      </Card>
      <Save {...saver} changed={edits.changed.length > 0} save={save} discard={edits.discard}
        invalid={edits.valid ? undefined : 'The name is not valid.'} />
    </>
  );
}
