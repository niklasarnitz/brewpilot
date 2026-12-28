import { useCallback, useState } from 'react';
import type { MachineSettings } from '@/ble/machine-settings';
import { doseModeLabels } from '@/ble/protocol';
import { type CommandForm, CommandPage } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { Choice } from '@/components/ui/choice';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { dosesUnavailable, loadSettings } from '@/lib/doses';

export default function DoseMode() {
  return <CommandPage content={ModeContent} load={loadSettings} />;
}

function ModeContent(form: CommandForm<MachineSettings>) {
  const { mode, doseState } = form.data;
  const unavailable = doseState === 'unavailable';
  return (
    <>
      {unavailable && <Notice message={`${dosesUnavailable}, then pull down to refresh.`} />}
      <ChangeMode key={mode} {...form} blocked={form.blocked || unavailable} />
      <Text tone="muted" variant="detail">
        Brew by weight weighs every shot. Program by weight weighs one shot to set a key in Volumetric or Timed, then no scale is needed.
      </Text>
    </>
  );
}

function ChangeMode({ data: { mode, revision }, blocked, run }: CommandForm<MachineSettings>) {
  const [nextMode, setNextMode] = useState(mode);
  const write = useCallback(() => run((commands) => commands.setMode(revision, nextMode)), [nextMode, revision, run]);
  return (
    <Card className="gap-3">
      <Choice blocked={blocked} label="Dose mode" onChange={setNextMode} options={doseModeLabels} value={nextMode} />
      <Text tone="muted" variant="detail">Current mode: {doseModeLabels[mode]}. Continuous does not use a dose target.</Text>
      <WriteAction
        confirm={{
          title: `Switch to ${doseModeLabels[nextMode]}?`,
          message: 'This clears all four dose targets and learned corrections. Dose names and counters stay unchanged.',
          label: 'Switch mode',
        }}
        destructive label="Change mode" off={blocked || nextMode === mode} waiting="Changing…" write={write} />
    </Card>
  );
}
