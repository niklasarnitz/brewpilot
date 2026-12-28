import { use } from 'react';
import { View } from 'react-native';
import { diagnosticCodes, type MachineCommands, readDiagnosticTotals } from '@/ble/machine-settings';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { Notice } from '@/components/ui/notice';
import { Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { occurredFaults, occurrenceLabel } from '@/lib/diagnostic-events';
import { formatCount } from '@/lib/format';

async function load(commands: MachineCommands) {
  const totals = await readDiagnosticTotals(commands);
  if (!totals.some(Boolean)) throw new Error('No fault totals');
  return totals;
}

export default function FaultTotals() {
  const { check } = use(MachineContext)!;
  return <CommandPage load={load} content={Totals} reloadOn={check.additions} readOnly />;
}

function Totals({ data: totals }: CommandForm<Awaited<ReturnType<typeof load>>>) {
  const faults = occurredFaults(totals);
  const unread = diagnosticCodes.filter((_, code) => !totals[code]);
  return (
    <>
      <Notice message={unread.length ? `Could not read: ${unread.join(', ')}. Pull down to try again.` : ''} />
      {(faults.length > 0 || !unread.length) && (
        <Text variant="detail" tone="muted">
          {faults.length ? 'Since the last clear. Faults that never occurred are not listed.' : 'No faults since the last clear.'}
        </Text>
      )}
      {faults.length > 0 && (
        <Card className="py-1">
          <Rows>
            {faults.map((fault) => {
              const tone = fault.active ? 'error' : undefined;
              return (
                <View key={fault.code} className="flex-row items-center gap-3 py-2">
                  <View className="flex-1">
                    <Text tone={tone}>{diagnosticCodes[fault.code]}</Text>
                    <Text variant="detail" tone="muted">{occurrenceLabel(fault)}</Text>
                  </View>
                  {fault.count > 0 && (
                    <Text tone={tone ?? 'muted'} className="tabular-nums"
                      accessibilityLabel={`${formatCount(fault.count)} ${fault.count === 1 ? 'time' : 'times'}`}>
                      {formatCount(fault.count)} ×
                    </Text>
                  )}
                </View>
              );
            })}
          </Rows>
        </Card>
      )}
    </>
  );
}
