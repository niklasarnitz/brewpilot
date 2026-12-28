import { useCallback, useEffect, useId } from 'react';
import { Alert } from 'react-native';
import { usePreventRemove } from 'expo-router';
import { createLeaveGuard, type GuardedPage } from '@/lib/leave-guard';

export const leaveGuard = createLeaveGuard(({ blocked, stay, discard, save }) => {
  Alert.alert('Save changes?', blocked ? `Saving is not possible now. ${blocked}` : 'Your changes have not been saved to the machine.', [
    { text: 'Stay', style: 'cancel', onPress: stay },
    { text: 'Discard', style: 'destructive', onPress: discard },
    ...(save ? [{ text: 'Save', onPress: save }] : []),
  ], { cancelable: true, onDismiss: stay });
});

// Asks before a page with unsaved input is left. Returns its save.
// The tabs and LinkRow go through leaveGuard themselves, they don't remove the page.
export function useLeaveGuard(page: GuardedPage) {
  const id = useId();
  useEffect(() => leaveGuard.show(id, page));
  useEffect(() => () => leaveGuard.remove(id), [id]);
  usePreventRemove(page.changed || page.saving, ({ repeat }) => leaveGuard.leave(repeat));
  return useCallback(() => void leaveGuard.save(id), [id]);
}
