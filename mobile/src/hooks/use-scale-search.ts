import { useFocusEffect } from 'expo-router';
import { useCallback, useState } from 'react';
import type { FoundScale, MachineCommands } from '@/ble/machine-settings';
import { MachineCommandRejected } from '@/lib/machine-commands';

// The paired scale stays disconnected while the machine searches, so never leave a search running.
const searchMs = 30_000;
const pollMs = 1000;

function searchIssue(error: unknown) {
  if (error instanceof MachineCommandRejected) {
    if (error.result === 1) return 'The machine is busy. Wait until it is idle, then search again.';
    if (error.result === 3) return 'This firmware cannot search for scales. Update the machine, then try again.';
  }
  return 'The search was interrupted. Try again.';
}

export function useScaleSearch(commands: MachineCommands, startNow: boolean) {
  const [searching, setSearching] = useState(startNow);
  const [found, setFound] = useState<FoundScale[]>();
  const [issue, setIssue] = useState('');

  useFocusEffect(useCallback(() => {
    if (!searching) return;
    let active = true;
    async function search() {
      const end = Date.now() + searchMs;
      try {
        while (active && Date.now() < end) {
          const scales = await commands.searchScales();
          if (!active) return;
          setFound(scales);
          await new Promise((resolve) => setTimeout(resolve, pollMs));
        }
      } catch (error) {
        if (active) setIssue(searchIssue(error));
      }
      if (active) setSearching(false);
    }
    void search();
    return () => { active = false; };
  }, [commands, searching]));

  const start = useCallback(() => {
    setFound(undefined);
    setIssue('');
    setSearching(true);
  }, []);
  const stop = useCallback(() => setSearching(false), []);
  return { searching, found, issue, start, stop };
}
