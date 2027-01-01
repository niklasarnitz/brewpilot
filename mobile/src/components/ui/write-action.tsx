import { type ReactNode, useState } from 'react';
import { Pressable } from 'react-native';
import { Action } from '@/components/ui/action';
import { Text } from '@/components/ui/text';
import { confirmChange } from '@/lib/confirm-change';

type WriteProps = Readonly<{
  confirm?: Readonly<{ label: string; message: string; title: string }>;
  label: string;
  off: boolean;
  waiting: string;
  write: () => Promise<unknown>;
}>;

function useWrite({ confirm, write }: Pick<WriteProps, 'confirm' | 'write'>) {
  const [writing, setWriting] = useState(false);

  async function run() {
    setWriting(true);
    await write();
    setWriting(false);
  }

  function press() {
    if (confirm) confirmChange(confirm.title, confirm.message, confirm.label, () => void run());
    else void run();
  }

  return { writing, press };
}

// Changes the machine at once, without Save. Its label changes while it writes.
export function WriteAction({ label, waiting, destructive, off, ...action }: Readonly<{ destructive?: boolean }> & WriteProps) {
  const { writing, press } = useWrite(action);
  return <Action destructive={destructive} label={writing ? waiting : label} off={off} run={press} />;
}

// A value that a tap changes, always after a question. The page has to say so above the rows.
// The value is colored while a tap works. Screen readers get spoken instead of the label, and the hint.
export function WriteRow({ icon, label, spoken = label, value, hint, waiting, off, ...action }: Omit<WriteProps, 'confirm'> & Readonly<{
  confirm: NonNullable<WriteProps['confirm']>; hint: string; icon?: ReactNode; spoken?: string; value: string;
}>) {
  const { writing, press } = useWrite(action);
  const shown = writing ? waiting : value;
  return (
    <Pressable
      accessibilityHint={hint}
      accessibilityLabel={`${spoken}, ${shown}`}
      accessibilityRole="button"
      accessibilityState={{ disabled: off }}
      className="min-h-12 flex-row items-center gap-3 py-1.5 active:opacity-60"
      disabled={off}
      onPress={press}
    >
      {icon}
      <Text className="min-w-20 flex-1">{label}</Text>
      <Text className="shrink text-right tabular-nums" tone={off ? 'muted' : 'accent'}>{shown}</Text>
    </Pressable>
  );
}
