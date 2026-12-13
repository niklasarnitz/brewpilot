import { useEffect, useState } from 'react';
import { checkReleases, Release } from '@/ble/firmware';
import type { Session } from '@/context/machine';

type Board = Session['board'];
type Check = { board: Board; attempt: number; release?: Release; error: string };

// Results remember which board and attempt they belong to, so a new board or retry
// shows "checking" without resetting state inside the effect.
export function useFirmware(board: Board) {
  const [attempt, setAttempt] = useState(0);
  const [result, setResult] = useState<Check>();
  const [failure, setFailure] = useState<{ board: Board; message: string }>();
  useEffect(() => {
    if (!board?.install) return;
    let active = true;
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), 15000);
    checkReleases(board, controller.signal)
      .then(
        (release) => ({ release, error: '' }),
        () => ({ release: undefined, error: 'Could not check GitHub for updates.' }),
      )
      .then((outcome) => {
        clearTimeout(timer);
        if (active) setResult({ board, attempt, ...outcome });
      });
    return () => {
      active = false;
      clearTimeout(timer);
      controller.abort();
    };
  }, [board, attempt]);
  const current = result?.board === board ? result : undefined;
  const installError = failure && failure.board === board ? failure.message : '';
  return {
    release: current?.release,
    checking: !!board?.install && current?.attempt !== attempt,
    error: installError || (current?.attempt === attempt ? current.error : ''),
    setError: (message: string) => setFailure({ board, message }),
    check: () => {
      setFailure(undefined);
      setAttempt(attempt + 1);
    },
  };
}
