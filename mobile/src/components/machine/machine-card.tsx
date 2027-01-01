import { useCallback } from 'react';
import { Pressable, View } from 'react-native';
import { router } from 'expo-router';
import { Card } from '@/components/ui/card';
import { Text } from '@/components/ui/text';
import type { Session } from '@/context/machine';
import { leaveGuard } from '@/hooks/use-leave-guard';
import { appBuild } from '@/lib/app-build';
import { machineLabel, ownName } from '@/lib/machine-identity';

// The connected machine. Without onlyUpdate it can be renamed.
export function MachineCard({ session, onlyUpdate = false }: Readonly<{ session: Session; onlyUpdate?: boolean }>) {
  const { saved, snapshot, board } = session;
  const rename = useCallback(() => leaveGuard.leave(() => router.push('/settings/name')), []);
  if (!saved) return null;
  // Without an own name, the model is the headline.
  const model = ownName(saved.name) ? snapshot?.model : undefined;
  return (
    <Card className="gap-1">
      <View className="flex-row items-center gap-3">
        <Text selectable variant="headline" className="flex-1">{machineLabel(saved)}</Text>
        {!onlyUpdate && (
          <Pressable accessibilityRole="button" onPress={rename} hitSlop={12} className="active:opacity-60">
            <Text tone="accent">Rename</Text>
          </Pressable>
        )}
      </View>
      <Text variant="detail" tone="muted">{[model, board && `PCB ${board.pcb}`].filter(Boolean).join(' · ')}</Text>
      <Text selectable variant="detail" tone="muted">Machine ID · {saved.id}</Text>
      <Text selectable variant="detail" tone="muted">Firmware {board?.firmware} · App {appBuild}</Text>
    </Card>
  );
}
