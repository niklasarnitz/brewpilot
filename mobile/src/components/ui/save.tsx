import { View } from 'react-native';
import { Action } from '@/components/ui/action';
import { Notice } from '@/components/ui/notice';
import { Text } from '@/components/ui/text';
import { useLeaveGuard } from '@/hooks/use-leave-guard';

// The one Save of a page, below its fields. It only shows after a change and asks before the page is left.
export function Save({ changed, invalid, blocked, issue = '', saving, holding = false, saved, save, discard }: Readonly<{
  // Why saving is not possible now. The page shows it.
  blocked?: string;
  changed: boolean;
  discard: () => void;
  // Another write that must not be left alone runs.
  holding?: boolean;
  // What to correct first.
  invalid?: string;
  // Why the last save failed.
  issue?: string;
  save: () => Promise<boolean>;
  saved: boolean;
  saving: boolean;
}>) {
  const run = useLeaveGuard({ changed, saving: saving || holding, blocked: blocked ?? invalid, save, discard });
  const open = changed || saving;
  if (!open && !saved && !issue) return null;
  return (
    <View className="gap-3">
      <Notice message={issue} />
      {changed && !!invalid && <Text tone="error" variant="detail">{invalid}</Text>}
      {open && <Action label={saving ? 'Saving…' : 'Save'} off={saving || !!blocked || !!invalid} primary run={run} />}
      {!open && saved && (
        <Text accessibilityLiveRegion="polite" className="text-center" tone="live">Saved</Text>
      )}
    </View>
  );
}
