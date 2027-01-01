import { type ReactNode, useState } from 'react';
import { Pressable } from 'react-native';
import { Action } from '@/components/ui/action';
import { Text } from '@/components/ui/text';
import { confirmChange } from '@/lib/confirm-change';

type WriteProps = Readonly<{
  label: string;
  waiting: string;
  confirm?: Readonly<{ title: string; message: string; label: string }>;
  write: () => Promise<unknown>;
  off: boolean;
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
export function WriteAction({ label, waiting, destructive, off, ...action }: WriteProps & Readonly<{ destructive?: boolean }>) {
  const { writing, press } = useWrite(action);
  return <Action destructive={destructive} label={writing ? waiting : label} off={off} run={press} />;
}

// A value that a tap changes, always after a question. The page has to say so above the rows.
// The value is colored while a tap works. Screen readers get spoken instead of the label, and the hint.
export function WriteRow({ icon, label, spoken = label, value, hint, waiting, off, ...action }: Omit<WriteProps, 'confirm'> & Readonly<{
  icon?: ReactNode; spoken?: string; value: string; hint: string; confirm: NonNullable<WriteProps['confirm']>;
}>) {
  const { writing, press } = useWrite(action);
  const shown = writing ? waiting : value;
  return (
    <Pressable
      accessibilityRole="button"
      accessibilityLabel={`${spoken}, ${shown}`}
      accessibilityHint={hint}
      accessibilityState={{ disabled: off }}
      disabled={off}
      onPress={press}
      className="min-h-12 flex-row items-center gap-3 py-1.5 active:opacity-60"
    >
      {icon}
      <Text className="min-w-20 flex-1">{label}</Text>
      <Text tone={off ? 'muted' : 'accent'} className="shrink text-right tabular-nums">{shown}</Text>
    </Pressable>
  );
}
