import { type ComponentProps, use } from 'react';
import { View } from 'react-native';
import { formatScaleAddress, sameScale, scaleDrivers, type MachineCommands, type ScaleIdentity } from '@/ble/machine-settings';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Notice } from '@/components/ui/notice';
import { LinkRow } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { MachineContext } from '@/context/machine';
import { useScaleSearch } from '@/hooks/use-scale-search';
import { supportsWeightLearning } from '@/lib/program-progress';

async function loadAssignment(commands: MachineCommands) {
  const [settings, assignments] = await Promise.all([commands.settings(), commands.scaleAssignments()]);
  return { mode: settings.mode, doseState: settings.doseState, ...assignments };
}

type AssignmentForm = Pick<CommandForm<Awaited<ReturnType<typeof loadAssignment>>>, 'data' | 'commands' | 'blocked' | 'run'>;

type Removal = Pick<ComponentProps<typeof WriteAction>, 'confirm' | 'write'>;

export default function ScaleAssignment() {
  return <CommandPage load={loadAssignment} content={Assignment} />;
}

function Assignment({ data, commands, blocked, run }: AssignmentForm) {
  const { balance, snapshot } = use(MachineContext)!;
  const { primary, secondary } = data;
  const dual = snapshot?.model === 'La Cimbali M29 Select';

  const removePrimary: Removal = {
    confirm: secondary
      ? { title: 'Remove both scales?', message: 'The group 2 scale needs a primary scale, so both are removed.', label: 'Remove both' }
      : { title: 'Remove the scale?', message: 'Dosing by weight needs a paired scale.', label: 'Remove scale' },
    write: () => run((commands) => commands.removeScales()),
  };
  const removeSecondary: Removal = {
    confirm: { title: 'Remove the group 2 scale?', message: 'Both groups will share the primary scale.', label: 'Remove scale' },
    write: () => run((commands) => commands.setSecondaryScale(null)),
  };

  return (
    <>
      {balance && <ScaleStatus balance={balance} />}
      {dual && <Text variant="detail" tone="muted">With one scale, both groups share it. With two, the primary serves group 1 and the second serves group 2.</Text>}
      <PairedScale title={dual ? 'Primary scale' : 'Scale'} scale={primary} blocked={blocked}
        remove={primary ? removePrimary : undefined} />
      {dual && primary && (
        <PairedScale title="Group 2 scale" scale={secondary} blocked={blocked} remove={secondary ? removeSecondary : undefined} />
      )}
      <ScaleSearch data={data} dual={dual} commands={commands} blocked={blocked} run={run} />
      {supportsWeightLearning(data.mode, !!balance?.program, true) && (
        <Card className="py-0.5">
          <LinkRow label="Program by weight" href="/settings/program"
            off={blocked || data.doseState !== 'loaded' || !!balance?.monitorLost} />
        </Card>
      )}
    </>
  );
}

function PairedScale({ title, scale, blocked, remove }: Readonly<{
  title: string;
  scale?: ScaleIdentity;
  blocked: boolean;
  remove?: Removal;
}>) {
  return (
    <Card className="gap-1">
      <Text variant="headline">{title}</Text>
      <Text>{scale ? scaleDrivers[scale.driver] : 'Not paired'}</Text>
      {scale && <Text variant="detail" tone="muted">{formatScaleAddress(scale.address)}</Text>}
      {remove && <WriteAction destructive label={`Remove ${title.toLowerCase()}`} waiting="Removing…" off={blocked} {...remove} />}
    </Card>
  );
}

function ScaleSearch({ data: { primary, secondary }, dual, commands, blocked, run }: AssignmentForm & Readonly<{ dual: boolean }>) {
  const { searching, found, issue, start, stop } = useScaleSearch(commands, !primary);

  function pair(write: (commands: MachineCommands) => Promise<void>) {
    stop();
    return run(write);
  }

  return (
    <Card className="gap-3">
      <Text variant="headline">Nearby scales</Text>
      <Notice message={issue} />
      {found?.map((scale) => {
        const address = formatScaleAddress(scale.address);
        const paired = sameScale(scale, primary) || sameScale(scale, secondary);
        return (
          <View key={`${address}/${scale.addressType}`} className="flex-row flex-wrap items-center gap-3">
            <View className="flex-1 gap-1">
              <Text>{scale.name}</Text>
              <Text variant="detail" tone="muted">{scaleDrivers[scale.driver]} · {address}</Text>
            </View>
            {paired ? <Text tone="muted">Paired</Text> : (
              <WriteAction label={dual && primary ? 'Pair as primary' : 'Pair'} waiting="Pairing…" off={blocked}
                write={() => pair((machine) => machine.setScale(scale))} />
            )}
            {!paired && dual && primary && (
              <WriteAction label="Pair for group 2" waiting="Pairing…" off={blocked} write={() => pair((machine) => machine.setSecondaryScale(scale))} />
            )}
          </View>
        );
      })}
      {searching ? (
        <Text variant="detail" tone="muted" accessibilityLiveRegion="polite">
          Searching… Turn on the scale and disconnect it from other apps.
        </Text>
      ) : found?.length === 0 && !issue && (
        <Text variant="detail" tone="muted">No Acaia, Bookoo or Felicita scale found.</Text>
      )}
      <Action primary label={searching ? 'Stop search' : 'Search for scales'} off={blocked && !searching} run={searching ? stop : start} />
    </Card>
  );
}
