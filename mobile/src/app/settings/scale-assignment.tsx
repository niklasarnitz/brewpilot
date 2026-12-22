import { use } from 'react';
import { View } from 'react-native';
import { router } from 'expo-router';
import { formatScaleAddress, sameScale, scaleDrivers, type MachineCommands, type ScaleIdentity } from '@/ble/machine-settings';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { confirmChange } from '@/lib/confirm-change';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { useScaleSearch } from '@/hooks/use-scale-search';
import { supportsWeightLearning } from '@/lib/program-progress';

async function loadAssignment(commands: MachineCommands) {
  const [settings, assignments] = await Promise.all([commands.settings(), commands.scaleAssignments()]);
  return { mode: settings.mode, doseState: settings.doseState, ...assignments };
}

type AssignmentForm = Pick<CommandForm<Awaited<ReturnType<typeof loadAssignment>>>, 'data' | 'commands' | 'blocked' | 'run'>;

export default function ScaleAssignment() {
  return <CommandPage load={loadAssignment} content={Assignment} />;
}

function Assignment({ data, commands, blocked, run }: AssignmentForm) {
  const { balance, snapshot, dosing } = use(MachineContext)!;
  const { primary, secondary } = data;
  const dual = snapshot?.model === 'La Cimbali M29 Select';
  const calibrationGroups = dosing && balance && snapshot?.meters
    ? snapshot.groups.flatMap((group, i) => group.enabled ? [i + 1] : [])
    : [];

  function removePrimary() {
    confirmChange(secondary ? 'Remove both scales?' : 'Remove the scale?',
      secondary ? 'The group 2 scale needs a primary scale, so both are removed.' : 'Dosing by weight needs a paired scale.',
      secondary ? 'Remove both' : 'Remove scale', () => run((commands) => commands.removeScales()));
  }

  function removeSecondary() {
    confirmChange('Remove the group 2 scale?', 'Both groups will share the primary scale.', 'Remove scale',
      () => run((commands) => commands.setSecondaryScale(null)));
  }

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
        <Action label="Program by weight" off={blocked || data.doseState !== 'loaded' || !!balance?.monitorLost}
          run={() => router.push('/settings/program')} />
      )}
      {calibrationGroups.map((group) => (
        <Action key={group} label={`Calibrate group ${group}`} off={blocked}
          run={() => router.push({ pathname: '/settings/calibrate', params: { group } })} />
      ))}
    </>
  );
}

function PairedScale({ title, scale, blocked, remove }: Readonly<{
  title: string;
  scale?: ScaleIdentity;
  blocked: boolean;
  remove?: () => void;
}>) {
  return (
    <Card className="gap-1">
      <Text variant="headline">{title}</Text>
      <Text>{scale ? scaleDrivers[scale.driver] : 'Not paired'}</Text>
      {scale && <Text variant="detail" tone="muted">{formatScaleAddress(scale.address)}</Text>}
      {remove && <Action label={`Remove ${title.toLowerCase()}`} off={blocked} run={remove} />}
    </Card>
  );
}

function ScaleSearch({ data: { primary, secondary }, dual, commands, blocked, run }: AssignmentForm & Readonly<{ dual: boolean }>) {
  const { searching, found, issue, start, stop } = useScaleSearch(commands, !primary);

  function pair(write: (commands: MachineCommands) => Promise<void>) {
    stop();
    run(write);
  }

  return (
    <Card className="gap-3">
      <Text variant="headline">Nearby scales</Text>
      {!!issue && <Text accessibilityRole="alert" tone="error">{issue}</Text>}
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
              <Action label={dual && primary ? 'Pair as primary' : 'Pair'} off={blocked}
                run={() => pair((machine) => machine.setScale(scale))} />
            )}
            {!paired && dual && primary && (
              <Action label="Pair for group 2" off={blocked} run={() => pair((machine) => machine.setSecondaryScale(scale))} />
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
