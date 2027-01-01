import { useCallback } from 'react';
import { ShotResult } from '@/components/shot-result';
import { CloseButton } from '@/components/ui/close-button';
import { weightsOf, wholeTenths, type FinishedShot as Finished, type Shot } from '@/lib/shots';

// The machine's record arrives once the weight has settled. Until then the app's own samples stand in. The scale's
// last reading also stays if the record has no weight.
export function FinishedShot({ shot, record, name, twoGroups, targetWeight, close }: Readonly<{
  shot: Finished;
  record?: Shot;
  name: string;
  twoGroups: boolean;
  targetWeight: number; // Tenths of a gram.
  close: (key: string) => void;
}>) {
  const onClose = useCallback(() => close(shot.key), [close, shot.key]);
  const summary = record?.incomplete ? undefined : record;
  const watched = {
    button: shot.button, duration: wholeTenths(shot.seconds), targetWeight,
    pulses: shot.curve.at(-1)?.pulses ?? 0, targetPulses: 0,
  };
  const weight = summary?.weight ?? Math.round((weightsOf(shot.curve).at(-1)?.v ?? 0) * 10);
  return (
    <ShotResult shot={{ ...(summary ?? watched), weight }} name={name} curve={shot.curve}
      lead={twoGroups ? `Last shot · Group ${shot.group}` : 'Last shot'}
      close={<CloseButton label="Close last shot" onPress={onClose} />} />
  );
}
