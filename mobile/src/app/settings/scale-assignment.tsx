import { use, useState } from 'react';
import { router } from 'expo-router';
import { formatScaleAddress, parseScaleAddress, scaleDrivers, type MachineSettings } from '@/ble/machine-settings';
import { Choice, CommandPage, type CommandForm, loadSettings } from '@/components/machine/command-page';
import { ScaleStatus } from '@/components/machine/scale-status';
import { Action } from '@/components/ui/action';
import { Card } from '@/components/ui/card';
import { Field } from '@/components/ui/field';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';

const addressTypes = ['Public', 'Random', 'Resolved public', 'Resolved random'];

export default function ScaleAssignment() {
  return <CommandPage load={loadSettings} content={AssignmentContent} />;
}

function AssignmentContent(form: CommandForm<MachineSettings>) {
  return <Assignment key={JSON.stringify(form.data.scale)} {...form} />;
}

function Assignment({ data, blocked, run }: CommandForm<MachineSettings>) {
  const { balance, snapshot, dosing } = use(MachineContext)!;
  const scale = data.scale;
  const initial = scale ? formatScaleAddress(scale.address) : '';
  const [address, changeAddress] = useState(initial);
  const [type, changeType] = useState(scale?.addressType ?? 0);
  const [driver, changeDriver] = useState(scale?.driver ?? 0);
  const bytes = parseScaleAddress(address);
  const changed = !!bytes && (formatScaleAddress(bytes) !== initial || driver !== scale?.driver || type !== scale?.addressType);
  return (
    <>
      {balance && <ScaleStatus balance={balance} />}
      <Card className="gap-3">
        <Text variant="headline">{scale ? 'Assigned scale' : 'No scale assigned'}</Text>
        <Text variant="detail" tone="muted">This firmware uses one scale for the machine. Enter the scale’s Bluetooth address and address type to assign it.</Text>
        <Choice label="Scale brand" options={scaleDrivers} value={driver} onChange={changeDriver} blocked={blocked} />
        <Choice label="Address type" options={addressTypes} value={type} onChange={changeType} blocked={blocked} />
        <Text variant="detail" tone="muted">Bluetooth address</Text>
        <Field accessibilityLabel="Bluetooth address" defaultValue={initial} placeholder="AA:BB:CC:DD:EE:FF"
          autoCapitalize="characters" autoCorrect={false} editable={!blocked} onChangeText={changeAddress} />
        <Action primary label="Assign scale" off={blocked || !changed}
          run={() => { if (bytes) run((commands) => commands.setScale({ address: bytes, addressType: type, driver })); }} />
      </Card>
      {data.mode === 0 && balance?.program && (
        <Action label="Program by weight" off={blocked} run={() => router.push('/settings/program')} />
      )}
      {dosing && balance && snapshot?.meters && snapshot.groups.map((group, i) => group.enabled && (
        <Action key={i} label={`Calibrate group ${i + 1}`} off={blocked}
          run={() => router.push({ pathname: '/settings/calibrate', params: { group: i + 1 } })} />
      ))}
    </>
  );
}
