import { createContext } from 'react';
import type { useFirmware } from '@/hooks/use-firmware';
import type { useMachine } from '@/hooks/use-machine';

export type Session = ReturnType<typeof useMachine>;
export const MachineContext = createContext<(Session & { firmware: ReturnType<typeof useFirmware> }) | null>(null);

export function supportsCommands({ board, available }: Session) {
  return board?.protocol === 3 || available.includes('lan');
}
