import { type MachineCommands, type MachineSettings } from '@/ble/machine-settings';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { NumberField } from '@/components/ui/field';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { useEdits } from '@/hooks/use-edits';
import { parseSeconds, secondsText } from '@/lib/format';

const loadSettings = (commands: MachineCommands) => commands.settings();
const parse = (_: 'tea', text: string) => parseSeconds(text, 1);

export default function HotWater() {
  return <CommandPage load={loadSettings} content={HotWaterContent} />;
}

function HotWaterContent({ data: { teaMs }, save: write, saver }: CommandForm<MachineSettings>) {
  const edits = useEdits({ tea: teaMs ? secondsText(teaMs) : '' }, parse);
  const next = parse('tea', edits.text('tea'));

  function save() {
    return write(async (commands) => {
      if (next !== undefined) await commands.setTea(next);
    });
  }

  return (
    <>
      <Card className="gap-3">
        <NumberField key={edits.id('tea')} label="Duration (s)" accessibilityLabel="Hot water duration in seconds" decimal
          {...edits.input('tea')} editable={!saver.saving} />
        <Text variant="detail" tone={edits.valid ? 'muted' : 'error'}>
          Enter seconds above 0, with up to three decimals. Press the hot water key again to stop early.
        </Text>
      </Card>
      <Save {...saver} changed={edits.changed.length > 0} save={save} discard={edits.discard}
        invalid={edits.valid ? undefined : 'The duration is not valid.'} />
    </>
  );
}
