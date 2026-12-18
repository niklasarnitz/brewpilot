import { useEffect, useState } from 'react';
import { Alert } from 'react-native';
import { router, usePreventRemove } from 'expo-router';

// Blocks leaving a settings page while it saves and asks before discarding edits.
// leave() goes back once the page has re-rendered without the guard.
export function useLeaveGuard(dirty: boolean, locked: boolean) {
  const [leaving, setLeaving] = useState(false);
  const [discarded, setDiscarded] = useState(false);
  usePreventRemove(!leaving && !discarded && (dirty || locked), ({ repeat }) => {
    if (locked) return;
    Alert.alert('Discard changes?', 'Your changes have not been saved to the machine.', [
      { text: 'Keep editing', style: 'cancel' },
      {
        text: 'Discard',
        style: 'destructive',
        // Dispatching the blocked action again is blocked again; repeat() lifts the guard first.
        onPress: () => {
          setDiscarded(true);
          repeat();
        },
      },
    ]);
  });
  useEffect(() => {
    if (leaving) router.back();
  }, [leaving]);
  return () => setLeaving(true);
}
