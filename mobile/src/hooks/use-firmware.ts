import { useCallback, useEffect, useState } from 'react';
import { checkReleases, Release } from '@/ble/firmware';
import type { Session } from '@/context/machine';

type Board = Session['board'];
type Check = { attempt: number; board: Board; error: string; release?: Release };

// Results remember which board and attempt they belong to, so a new board or retry
// shows "checking" without resetting state inside the effect. An install error belongs to
// the machine's ID, so it survives the new board object of an automatic reconnect.
export function useFirmware(board: Board) {
  const [attempt, setAttempt] = useState(0);
  const [result, setResult] = useState<Check>();
  const [failure, setFailure] = useState<{ id?: string; message: string }>();
  useEffect(() => {
    if (!board?.install) return;
    let active = true;
    const controller = new AbortController();
    const timer = setTimeout(() => controller.abort(), 15_000);
    function finish(error: string, release?: Release) {
      clearTimeout(timer);
      if (active) setResult({ board, attempt, release, error });
    }
    checkReleases(board, controller.signal)
      .then((release) => finish('', release))
      .catch(() => finish('Could not check GitHub for updates.'));
    return () => {
      active = false;
      clearTimeout(timer);
      controller.abort();
    };
  }, [board, attempt]);
  const current = result?.board === board ? result : undefined;
  const installError = failure && failure.id === board?.id ? failure.message : '';
  const id = board?.id;
  const setError = useCallback((message: string) => setFailure({ id, message }), [id]);
  const check = useCallback(() => {
    setFailure(undefined);
    setAttempt(attempt + 1);
  }, [attempt]);
  return {
    release: current?.release,
    checking: !!board?.install && current?.attempt !== attempt,
    error: installError || (current?.attempt === attempt ? current.error : ''),
    setError,
    check,
  };
}
