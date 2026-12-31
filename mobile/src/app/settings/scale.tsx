import { useCallback } from 'react';
import { View } from 'react-native';
import {
  formatScaleAddress, type FoundScale, type MachineCommands, sameScale, scaleDrivers, type ScaleIdentity,
} from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { type CommandForm, CommandPage } from '@/components/machine/command-page';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Column } from '@/components/ui/column';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { WriteAction } from '@/components/ui/write-action';
import { useSession } from '@/context/machine';
import { useScaleSearch } from '@/hooks/use-scale-search';

const loadAssignment = (commands: MachineCommands) => commands.scaleAssignments();

type AssignmentForm = Pick<CommandForm<Awaited<ReturnType<typeof loadAssignment>>>, 'blocked' | 'commands' | 'data' | 'run'>;

export default function Scale() {
  return <CommandPage content={Assignment} load={loadAssignment} />;
}

function Assignment({ data, commands, blocked, run }: AssignmentForm) {
  const { snapshot } = useSession();
  const { primary, secondary } = data;
  const dual = hasTwoGroups(snapshot);

  const removePrimary = useCallback(() => run((commands) => commands.removeScales()), [run]);
  const removeSecondary = useCallback(() => run((commands) => commands.setSecondaryScale(null)), [run]);

  return (
    <>
      {dual && <Text tone="muted" variant="detail">With one scale, both groups share it. With two, the primary serves group 1 and the second serves group 2.</Text>}
      <PairedScale blocked={blocked} question={secondary
          ? { title: 'Remove both scales?', message: 'The group 2 scale needs a primary scale, so both are removed.', label: 'Remove both' }
          : { title: 'Remove the scale?', message: 'Dosing by weight needs a paired scale.', label: 'Remove scale' }} remove={removePrimary}
        scale={primary} title={dual ? 'Primary scale' : 'Scale'} />
      {dual && primary && (
        <PairedScale blocked={blocked}
          question={{ title: 'Remove the group 2 scale?', message: 'Both groups will share the primary scale.', label: 'Remove scale' }}
          remove={removeSecondary} scale={secondary} title="Group 2 scale" />
      )}
      <ScaleSearch blocked={blocked} commands={commands} data={data} dual={dual} run={run} />
    </>
  );
}

function PairedScale({ title, scale, blocked, remove, question }: Readonly<{
  blocked: boolean;
  question: Readonly<{ label: string; message: string; title: string }>;
  remove: () => Promise<boolean>;
  scale?: ScaleIdentity;
  title: string;
}>) {
  return (
    <Card className="gap-1">
      <Text variant="headline">{title}</Text>
      <Text>{scale ? scaleDrivers[scale.driver] : 'Not paired'}</Text>
      {scale && <Text tone="muted" variant="detail">{formatScaleAddress(scale.address)}</Text>}
      {scale && (
        <WriteAction confirm={question} destructive label={`Remove ${title.toLowerCase()}`} off={blocked} waiting="Removing…"
          write={remove} />
      )}
    </Card>
  );
}

function NearbyScale({ scale, paired, second, blocked, pair }: Readonly<{
  blocked: boolean;
  pair: (write: (commands: MachineCommands) => Promise<void>) => Promise<boolean>;
  paired: boolean;
  scale: FoundScale;
  // It can also become the scale of group 2.
  second: boolean;
}>) {
  const pairPrimary = useCallback(() => pair((machine) => machine.setScale(scale)), [pair, scale]);
  const pairSecondary = useCallback(() => pair((machine) => machine.setSecondaryScale(scale)), [pair, scale]);
  return (
    <View className="flex-row flex-wrap items-center gap-3">
      <View className="flex-1 gap-1">
        <Text>{scale.name}</Text>
        <Text tone="muted" variant="detail">{scaleDrivers[scale.driver]} · {formatScaleAddress(scale.address)}</Text>
      </View>
      {paired ? <Text tone="muted">Paired</Text>
        : <WriteAction label={second ? 'Pair as primary' : 'Pair'} off={blocked} waiting="Pairing…" write={pairPrimary} />}
      {!paired && second && <WriteAction label="Pair for group 2" off={blocked} waiting="Pairing…" write={pairSecondary} />}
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
      <Column>
        {found?.map((scale) => (
          <NearbyScale key={`${formatScaleAddress(scale.address)}/${scale.addressType}`} blocked={blocked} pair={pair}
            paired={sameScale(scale, primary) || sameScale(scale, secondary)} scale={scale} second={dual && !!primary} />
        ))}
      </Column>
      {searching ? (
        <Text accessibilityLiveRegion="polite" tone="muted" variant="detail">
          Searching… Turn on the scale and disconnect it from other apps.
        </Text>
      ) : found?.length === 0 && !issue && (
        <Text tone="muted" variant="detail">No Acaia, Bookoo or Felicita scale found.</Text>
      )}
      <Action label={searching ? 'Stop search' : 'Search for scales'} off={blocked && !searching} primary run={searching ? stop : start} />
    </Card>
  );
}
