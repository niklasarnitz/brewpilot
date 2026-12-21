import { createContext } from 'react';
import { newestProtocol } from '@/ble/protocol';
import type { useFirmware } from '@/hooks/use-firmware';
import type { useLanFirmware } from '@/hooks/use-lan-firmware';
import type { useMachine } from '@/hooks/use-machine';

export type Session = ReturnType<typeof useMachine>;
export const MachineContext = createContext<(Session & {
  firmware: ReturnType<typeof useFirmware>;
  lanFirmware: ReturnType<typeof useLanFirmware>;
}) | null>(null);

export function supportsCommands({ board, available }: Session) {
  return board?.protocol === newestProtocol || available.includes('lan');
}
