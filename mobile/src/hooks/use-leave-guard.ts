import { useEffect, useState } from 'react';
import { Alert } from 'react-native';
import { router, useNavigation, usePreventRemove } from 'expo-router';

// Blocks leaving a settings page while it saves and asks before discarding edits.
// leave() goes back once the page has re-rendered without the guard.
export function useLeaveGuard(dirty: boolean, locked: boolean) {
  const navigation = useNavigation();
  const [leaving, setLeaving] = useState(false);
  usePreventRemove(!leaving && (dirty || locked), ({ data }) => {
    if (locked) return;
    Alert.alert('Discard changes?', 'Your changes have not been saved to the machine.', [
      { text: 'Keep editing', style: 'cancel' },
      { text: 'Discard', style: 'destructive', onPress: () => navigation.dispatch(data.action) },
    ]);
  });
  useEffect(() => {
    if (leaving) router.back();
  }, [leaving]);
  return () => setLeaving(true);
}
