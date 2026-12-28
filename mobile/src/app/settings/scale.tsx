import { use, useCallback } from 'react';
import { View } from 'react-native';
import {
  formatScaleAddress, sameScale, scaleDrivers, type FoundScale, type MachineCommands, type ScaleIdentity,
} from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { MachineContext } from '@/context/machine';
import { useScaleSearch } from '@/hooks/use-scale-search';

const loadAssignment = (commands: MachineCommands) => commands.scaleAssignments();

type AssignmentForm = Pick<CommandForm<Awaited<ReturnType<typeof loadAssignment>>>, 'data' | 'commands' | 'blocked' | 'run'>;

export default function Scale() {
  return <CommandPage load={loadAssignment} content={Assignment} />;
}

function Assignment({ data, commands, blocked, run }: AssignmentForm) {
  const { snapshot } = use(MachineContext)!;
  const { primary, secondary } = data;
  const dual = hasTwoGroups(snapshot);

  const removePrimary = useCallback(() => run((commands) => commands.removeScales()), [run]);
  const removeSecondary = useCallback(() => run((commands) => commands.setSecondaryScale(null)), [run]);

  return (
    <>
      {dual && <Text variant="detail" tone="muted">With one scale, both groups share it. With two, the primary serves group 1 and the second serves group 2.</Text>}
      <PairedScale title={dual ? 'Primary scale' : 'Scale'} scale={primary} blocked={blocked}
        remove={removePrimary} question={secondary
          ? { title: 'Remove both scales?', message: 'The group 2 scale needs a primary scale, so both are removed.', label: 'Remove both' }
          : { title: 'Remove the scale?', message: 'Dosing by weight needs a paired scale.', label: 'Remove scale' }} />
      {dual && primary && (
        <PairedScale title="Group 2 scale" scale={secondary} blocked={blocked} remove={removeSecondary}
          question={{ title: 'Remove the group 2 scale?', message: 'Both groups will share the primary scale.', label: 'Remove scale' }} />
      )}
      <ScaleSearch data={data} dual={dual} commands={commands} blocked={blocked} run={run} />
    </>
  );
}

function PairedScale({ title, scale, blocked, remove, question }: Readonly<{
  title: string;
  scale?: ScaleIdentity;
  blocked: boolean;
  remove: () => Promise<boolean>;
  question: Readonly<{ title: string; message: string; label: string }>;
}>) {
  return (
    <Card className="gap-1">
      <Text variant="headline">{title}</Text>
      <Text>{scale ? scaleDrivers[scale.driver] : 'Not paired'}</Text>
      {scale && <Text variant="detail" tone="muted">{formatScaleAddress(scale.address)}</Text>}
      {scale && (
        <WriteAction destructive label={`Remove ${title.toLowerCase()}`} waiting="Removing…" off={blocked} confirm={question} write={remove} />
      )}
    </Card>
  );
}

function NearbyScale({ scale, paired, second, blocked, pair }: Readonly<{
  scale: FoundScale;
  paired: boolean;
  // It can also become the scale of group 2.
  second: boolean;
  blocked: boolean;
  pair: (write: (commands: MachineCommands) => Promise<void>) => Promise<boolean>;
}>) {
  const pairPrimary = useCallback(() => pair((machine) => machine.setScale(scale)), [pair, scale]);
  const pairSecondary = useCallback(() => pair((machine) => machine.setSecondaryScale(scale)), [pair, scale]);
  return (
    <View className="flex-row flex-wrap items-center gap-3">
      <View className="flex-1 gap-1">
        <Text>{scale.name}</Text>
        <Text variant="detail" tone="muted">{scaleDrivers[scale.driver]} · {formatScaleAddress(scale.address)}</Text>
      </View>
      {paired ? <Text tone="muted">Paired</Text>
        : <WriteAction label={second ? 'Pair as primary' : 'Pair'} waiting="Pairing…" off={blocked} write={pairPrimary} />}
      {!paired && second && <WriteAction label="Pair for group 2" waiting="Pairing…" off={blocked} write={pairSecondary} />}
    </View>
  );
}

function ScaleSearch({ data: { primary, secondary }, dual, commands, blocked, run }: AssignmentForm & Readonly<{ dual: boolean }>) {
  const { searching, found, issue, start, stop } = useScaleSearch(commands, !primary);

  const pair = useCallback((write: (commands: MachineCommands) => Promise<void>) => {
    stop();
    return run(write);
  }, [run, stop]);

  return (
    <Card className="gap-3">
      <Text variant="headline">Nearby scales</Text>
      <Notice message={issue} />
      {found?.map((scale) => (
        <NearbyScale key={`${formatScaleAddress(scale.address)}/${scale.addressType}`} scale={scale} blocked={blocked} pair={pair}
          paired={sameScale(scale, primary) || sameScale(scale, secondary)} second={dual && !!primary} />
      ))}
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
