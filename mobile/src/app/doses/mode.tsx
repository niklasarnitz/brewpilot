import { useState } from 'react';
import { doseModeLabels } from '@/ble/protocol';
import { type MachineCommands, type MachineSettings } from '@/ble/machine-settings';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { Choice } from '@/components/ui/choice';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { dosesUnavailable } from '@/lib/doses';

const loadSettings = (commands: MachineCommands) => commands.settings();

export default function DoseMode() {
  return <CommandPage load={loadSettings} content={ModeContent} />;
}

function ModeContent(form: CommandForm<MachineSettings>) {
  const { mode, doseState } = form.data;
  const unavailable = doseState === 'unavailable';
  return (
    <>
      {unavailable && <Notice message={`${dosesUnavailable}, then pull down to refresh.`} />}
      <ChangeMode key={mode} {...form} blocked={form.blocked || unavailable} />
      <Text variant="detail" tone="muted">
        Brew by weight weighs every shot. Program by weight weighs one shot to set a key in Volumetric or Timed, then no scale is needed.
      </Text>
    </>
  );
}

function ChangeMode({ data: { mode, revision }, blocked, run }: CommandForm<MachineSettings>) {
  const [nextMode, setNextMode] = useState(mode);
  return (
    <Card className="gap-3">
      <Choice label="Dose mode" options={doseModeLabels} value={nextMode} onChange={setNextMode} blocked={blocked} />
      <Text variant="detail" tone="muted">Current mode: {doseModeLabels[mode]}. Continuous does not use a dose target.</Text>
      <WriteAction destructive label="Change mode" waiting="Changing…" off={blocked || nextMode === mode}
        confirm={{
          title: `Switch to ${doseModeLabels[nextMode]}?`,
          message: 'This clears all four dose targets and learned corrections. Dose names and counters stay unchanged.',
          label: 'Switch mode',
        }}
        write={() => run((commands) => commands.setMode(revision, nextMode))} />
    </Card>
  );
}
