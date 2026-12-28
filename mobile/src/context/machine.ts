import { createContext } from 'react';
import type { useFirmware } from '@/hooks/use-firmware';
import type { useMachine } from '@/hooks/use-machine';
import type { useMachineCheck } from '@/hooks/use-machine-check';

export type Session = ReturnType<typeof useMachine>;
export const MachineContext = createContext<(Session & {
  check: ReturnType<typeof useMachineCheck>;
  firmware: ReturnType<typeof useFirmware>;
}) | null>(null);

export function supportsCommands({ connected }: Session) {
  return connected;
}
