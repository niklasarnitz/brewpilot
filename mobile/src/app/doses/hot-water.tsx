import { useCallback } from 'react';
import type { MachineSettings } from '@/ble/machine-settings';
import { type CommandForm, CommandPage } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { NumberField } from '@/components/ui/field';
import { Save } from '@/components/ui/save';
import { Text } from '@/components/ui/text';
import { useEdits } from '@/hooks/use-edits';
import { loadSettings } from '@/lib/doses';
import { parseSeconds, secondsText } from '@/lib/format';

const parse = (_: 'tea', text: string) => parseSeconds(text, 1);

export default function HotWater() {
  return <CommandPage content={HotWaterContent} load={loadSettings} />;
}

function HotWaterContent({ data: { teaMs }, save: write, saver }: CommandForm<MachineSettings>) {
  const edits = useEdits({ tea: teaMs ? secondsText(teaMs) : '' }, parse);
  const next = parse('tea', edits.text('tea'));

  const save = useCallback(() => write(async (commands) => {
    if (next !== undefined) await commands.setTea(next);
  }), [next, write]);

  return (
    <>
      <Card className="gap-3">
        <NumberField key={edits.id('tea')} accessibilityLabel="Hot water duration in seconds" decimal label="Duration (s)"
          {...edits.input('tea')} editable={!saver.saving} />
        <Text tone={edits.valid ? 'muted' : 'error'} variant="detail">
          Enter seconds above 0, with up to three decimals. Press the hot water key again to stop early.
        </Text>
      </Card>
      <Save {...saver} changed={edits.changed.length > 0} discard={edits.discard}
        invalid={edits.valid ? undefined : 'The duration is not valid.'} save={save} />
    </>
  );
}
