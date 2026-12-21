import { useCallback, useEffect, useLayoutEffect, useRef, useState } from 'react';
import type { Session } from '@/context/machine';
import { decodeLanFirmware, encodeFirmwareTicket, FirmwareHttpError, lanFirmwareOffer, reconcileFirmware, reconcileFirmwareFromBle,
  type LanFirmwareAttempt, type LanFirmwareOffer, type LanFirmwareStatus } from '@/lib/lan-firmware';

type Link = NonNullable<Session['wifiFirmware']>;
type Read = { link: Link; state?: LanFirmwareStatus; error?: string; unsupported?: boolean };

export function useLanFirmware(id: string | undefined, link: Link | undefined, board: Session['board'], blocked: boolean) {
  const latest = useRef<Read>(undefined);
  const attempts = useRef(new Map<string, LanFirmwareAttempt>());
  const blockedNow = useRef(blocked);
  const [read, setRead] = useState<Read>();
  const [history, setHistory] = useState<ReadonlyMap<string, LanFirmwareAttempt>>(new Map());
  useLayoutEffect(() => { blockedNow.current = blocked; }, [blocked]);

  const remember = useCallback((attempt: LanFirmwareAttempt) => {
    attempts.current.set(attempt.id, attempt);
    setHistory(new Map(attempts.current));
  }, []);

  useEffect(() => {
    if (!link) return;
    const current = link;
    let watching = true;
    let timer: ReturnType<typeof setTimeout>;
    function report(value: Read) {
      latest.current = value;
      setRead(value);
    }
    async function poll() {
      // A GET queued before a confirmation cannot reconcile the new POST.
      const before = attempts.current.get(current.id);
      try {
        const state = decodeLanFirmware(await current.firmware());
        if (!watching || !current.active()) return;
        report({ link: current, state });
        if (before && before === attempts.current.get(current.id)) {
          const next = reconcileFirmware(before, state);
          if (next !== before) remember(next);
        }
      } catch (error) {
        if (!watching || !current.active()) return;
        if (error instanceof FirmwareHttpError && error.status === 404) {
          report({ link: current, unsupported: true });
          return;
        }
        report({ link: current, error: 'Could not read firmware status over Wi-Fi.' });
      }
      timer = setTimeout(() => void poll(), statePollDelay(attempts.current.get(current.id)?.stage));
    }
    void poll();
    return () => { watching = false; clearTimeout(timer); };
  }, [link, remember]);

  const previous = id ? history.get(id) : undefined;
  const current = read?.link === link ? read : undefined;
  const state = current?.state;
  const offer = state && previous?.stage !== 'sending' ? lanFirmwareOffer(state, previous?.offer.ticket) : undefined;
  const lanCanReport = !!link && !current?.unsupported && !current?.error;

  useEffect(() => {
    if (lanCanReport || !previous || !board || attempts.current.get(previous.id) !== previous) return;
    const next = reconcileFirmwareFromBle(previous, board);
    if (next !== previous) remember(next);
  }, [board, lanCanReport, previous, remember]);

  async function check() {
    if (!link?.active() || blockedNow.current || latest.current?.link !== link || latest.current.state?.phase !== 'idle') return false;
    await link.checkFirmware();
    return true;
  }

  async function install(confirmed: LanFirmwareOffer) {
    if (!link?.active() || blockedNow.current) return false;
    const fetched = latest.current;
    if (fetched?.link !== link || !fetched.state) return false;
    const prior = attempts.current.get(link.id);
    const candidate = lanFirmwareOffer(fetched.state, prior?.offer.ticket);
    if (prior?.stage === 'sending' || !candidate || candidate.ticket !== confirmed.ticket || candidate.version !== confirmed.version) return false;

    // Claim synchronously, before yielding to the shared queue. All later traffic is GET only.
    const attempt: LanFirmwareAttempt = {
      id: link.id, offer: confirmed, stage: 'sending', startedAt: performance.now(), admitted: false,
      bootId: fetched.state.bootId, installedBefore: fetched.state.installed,
    };
    remember(attempt);
    try {
      await link.installFirmware(encodeFirmwareTicket(confirmed.ticket));
      remember({ ...attempt, stage: 'accepted', admitted: true });
    } catch (error) {
      const declined = error instanceof FirmwareHttpError && [400, 401, 404, 409].includes(error.status);
      remember({ ...attempt, stage: declined ? 'declined' : 'unconfirmed' });
    }
    return true;
  }

  return { connected: !!link, unsupported: current?.unsupported, state, error: current?.error, offer, attempt: previous, check, install };
}

function statePollDelay(stage: LanFirmwareAttempt['stage'] | undefined) {
  return stage === 'sending' || stage === 'accepted' || stage === 'installing' || stage === 'restarting' ? 1500 : 5000;
}
