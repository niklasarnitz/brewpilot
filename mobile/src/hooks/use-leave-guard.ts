import { useEffect, useState } from 'react';
import { router, usePreventRemove } from 'expo-router';
import { confirmChange } from '@/lib/confirm-change';

// Blocks leaving a settings page while it saves and asks before discarding edits.
// leave() goes back once the page has re-rendered without the guard.
export function useLeaveGuard(dirty: boolean, locked: boolean) {
  const [leaving, setLeaving] = useState(false);
  const [discarded, setDiscarded] = useState(false);
  usePreventRemove(!leaving && !discarded && (dirty || locked), ({ repeat }) => {
    if (locked) return;
    confirmChange('Discard changes?', 'Your changes have not been saved to the machine.', 'Discard', () => {
      // Dispatching the blocked action again is blocked again; repeat() lifts the guard first.
      setDiscarded(true);
      repeat();
    }, { cancel: 'Keep editing' });
  });
  useEffect(() => {
    if (leaving) router.back();
  }, [leaving]);
  return () => setLeaving(true);
}
