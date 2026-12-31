import { useCallback } from 'react';
import { ShotResult } from '@/components/shot-result';
import { CloseButton } from '@/components/ui/close-button';
import { type FinishedShot as Finished, type Shot, weightsOf, wholeTenths } from '@/lib/shots';

// The machine's record arrives once the weight has settled. Until then the app's own samples stand in. The scale's
// last reading also stays if the record has no weight. Without any reading the pulses stand there.
export function FinishedShot({ shot, record, name, twoGroups, targetWeight, close }: Readonly<{
  close: (key: string) => void;
  name: string;
  record?: Shot;
  shot: Finished;
  targetWeight: number; // Tenths of a gram.
  twoGroups: boolean;
}>) {
  const onClose = useCallback(() => close(shot.key), [close, shot.key]);
  const summary = record?.incomplete ? undefined : record;
  const watched = {
    button: shot.button, duration: wholeTenths(shot.seconds), targetWeight,
    pulses: shot.curve.at(-1)?.pulses ?? 0, targetPulses: 0,
  };
  const last = weightsOf(shot.curve).at(-1);
  const weight = summary?.weight ?? (last ? Math.round(last.v * 10) : null);
  return (
    <ShotResult close={<CloseButton label="Close last shot" onPress={onClose} />} curve={shot.curve}
      lead={twoGroups ? `Last shot · Group ${shot.group}` : 'Last shot'} name={name} shot={{ ...(summary ?? watched), weight }} />
  );
}
