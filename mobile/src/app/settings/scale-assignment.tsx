import { use, useState } from 'react';
import { router } from 'expo-router';
import { formatScaleAddress, parseScaleAddress, scaleDrivers, type MachineCommands, type ScaleIdentity } from '@/ble/machine-settings';
import { Choice, CommandPage, type CommandForm, confirmChange } from '@/components/machine/command-page';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { MachineCommandRejected } from '@/lib/machine-commands';
import { supportsWeightLearning } from '@/lib/program-progress';

const addressTypes = ['Public', 'Random', 'Resolved public', 'Resolved random'];

async function loadAssignment(commands: MachineCommands) {
  const settings = await commands.settings();
  const assignments = await commands.scaleAssignments().catch((error: unknown) => {
    // Older protocol 3 firmware rejects an unknown operation as Invalid.
    if (error instanceof MachineCommandRejected && error.result === 3) return undefined;
    throw error;
  });
  return { mode: settings.mode, doseState: settings.doseState, assignments,
    primary: assignments ? assignments.primary : settings.scale };
}

export default function ScaleAssignment() {
  return <CommandPage load={loadAssignment} content={Assignment} />;
}

function Assignment({ data, blocked, run }: CommandForm<Awaited<ReturnType<typeof loadAssignment>>>) {
  const { balance, snapshot, dosing } = use(MachineContext)!;
  const { primary, assignments } = data;
  const secondary = assignments?.secondary;
  const dual = snapshot?.model === 'La Cimbali M29 Select';
  const calibrationGroups = dosing && balance && snapshot?.meters
    ? snapshot.groups.flatMap((group, i) => group.enabled ? [i + 1] : [])
    : [];

  function removeSecondary(savedPrimary: ScaleIdentity) {
    confirmChange('Remove the group 2 scale?', 'Both groups will share the primary scale.', 'Remove scale',
      () => run((commands) => commands.setScale(savedPrimary, null)));
  }

  return (
    <>
      {balance && <ScaleStatus balance={balance} />}
      {dual && <Text variant="detail" tone="muted">{assignments
        ? 'With one scale, both groups share it. With two, the primary serves group 1 and the second serves group 2.'
        : 'This firmware only exposes the primary scale in the app.'}</Text>}
      <IdentityForm key={`primary:${JSON.stringify(primary)}`} title={dual ? 'Primary scale' : 'Scale'}
        scale={primary} blocked={blocked} save={(value) => run((commands) => commands.setScale(value))} />
      {dual && assignments && (primary ? (
        <IdentityForm key={`secondary:${JSON.stringify(secondary)}`} title="Group 2 scale"
          scale={secondary} blocked={blocked} save={(value) => run((commands) => commands.setScale(primary, value))}
          remove={secondary ? () => removeSecondary(primary) : undefined} />
      ) : <Text variant="detail" tone="muted">Save a primary scale before assigning a scale to group 2.</Text>)}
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

function IdentityForm({ title, scale, blocked, save, remove }: Readonly<{
  title: string;
  scale?: ScaleIdentity;
  blocked: boolean;
  save: (identity: ScaleIdentity) => void;
  remove?: () => void;
}>) {
  const initial = scale ? formatScaleAddress(scale.address) : '';
  const [address, setAddress] = useState(initial);
  const [addressType, setAddressType] = useState(scale?.addressType ?? 0);
  const [driver, setDriver] = useState(scale?.driver ?? 0);
  const bytes = parseScaleAddress(address);
  const changed = !!bytes && (formatScaleAddress(bytes) !== initial || driver !== scale?.driver || addressType !== scale?.addressType);
  return (
    <Card className="gap-3">
      <Text variant="headline">{title}</Text>
      {!scale && <Text variant="detail" tone="muted">Not assigned</Text>}
      <Choice label={`${title} brand`} options={scaleDrivers} value={driver} onChange={setDriver} blocked={blocked} />
      <Choice label={`${title} address type`} options={addressTypes} value={addressType} onChange={setAddressType} blocked={blocked} />
      <Text variant="detail" tone="muted">Bluetooth address</Text>
      <Field accessibilityLabel={`${title} Bluetooth address`} defaultValue={initial} placeholder="AA:BB:CC:DD:EE:FF"
        autoCapitalize="characters" autoCorrect={false} editable={!blocked} onChangeText={setAddress} />
      <Action primary label={`Save ${title.toLowerCase()}`} off={blocked || !changed}
        run={() => { if (bytes) save({ address: bytes, addressType, driver }); }} />
      {remove && <Action label="Remove group 2 scale" off={blocked} run={remove} />}
    </Card>
  );
}
