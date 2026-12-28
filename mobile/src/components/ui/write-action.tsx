import { useState } from 'react';
import { Action } from '@/components/ui/action';
import { confirmChange } from '@/lib/confirm-change';

// Changes the machine at once, without Save. Its label changes while it writes.
export function WriteAction({ label, waiting, confirm, write, destructive, off }: Readonly<{
  label: string;
  waiting: string;
  confirm?: Readonly<{ title: string; message: string; label: string }>;
  write: () => Promise<unknown>;
  destructive?: boolean;
  off: boolean;
}>) {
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

  return <Action destructive={destructive} label={writing ? waiting : label} off={off} run={press} />;
}
