import { use } from 'react';
import { View } from 'react-native';
import { diagnosticCodes, type DiagnosticTotal, type MachineCommands } from '@/ble/machine-settings';
import { hasTwoGroups } from '@/ble/protocol';
import { CommandPage, type CommandForm } from '@/components/machine/command-page';
import { Card } from '@/components/ui/card';
import { Rows } from '@/components/ui/row';
import { Text } from '@/components/ui/text';
import { MachineContext } from '@/context/machine';
import { faultTitle, occurredFaults, occurrenceLabel } from '@/lib/diagnostic-events';
import { formatCount } from '@/lib/format';

// All or nothing, so that a lost connection does not replace the list with a part of it.
async function load(commands: MachineCommands) {
  const totals: DiagnosticTotal[] = [];
  for (let code = 0; code < diagnosticCodes.length; code++) totals.push(await commands.total(code));
  return totals;
}

export default function FaultTotals() {
  const { check } = use(MachineContext)!;
  return <CommandPage load={load} content={Totals} reloadOn={check.additions} readOnly />;
}

function Totals({ data: totals }: CommandForm<DiagnosticTotal[]>) {
  const twoGroups = hasTwoGroups(use(MachineContext)!.snapshot);
  const faults = occurredFaults(totals);
  return (
    <>
      <Text variant="detail" tone="muted">
        {faults.length ? 'Since the last clear. Faults that never occurred are not listed.' : 'No faults since the last clear.'}
      </Text>
      {faults.length > 0 && (
        <Card className="py-1">
          <Rows>
            {faults.map((fault) => {
              const tone = fault.active ? 'error' : undefined;
              return (
                <View key={fault.code} className="flex-row items-center gap-3 py-2">
                  <View className="flex-1">
                    <Text tone={tone}>{faultTitle(fault.code, fault.active, twoGroups)}</Text>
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
