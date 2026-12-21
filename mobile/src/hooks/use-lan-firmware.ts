import { useEffect, useLayoutEffect, useRef, useState } from 'react';
import type { Session } from '@/context/machine';
import { decodeLanFirmware, encodeFirmwareTicket, FirmwareHttpError, lanFirmwareOffer, reconcileFirmware,
  type LanFirmwareOffer, type LanFirmwareStatus } from '@/lib/lan-firmware';

type Link = NonNullable<Session['wifiFirmware']>;
type Attempt = {
  offer: LanFirmwareOffer;
  stage: ReturnType<typeof reconcileFirmware> | 'sending' | 'accepted' | 'declined';
};
type Read = { link: Link; state?: LanFirmwareStatus; error?: string; unsupported?: boolean };

export function useLanFirmware(id: string | undefined, link: Link | undefined, blocked: boolean) {
  const latest = useRef<Read>(undefined);
  const attempts = useRef(new Map<string, Attempt>());
  const blockedNow = useRef(blocked);
  const [read, setRead] = useState<Read>();
  const [history, setHistory] = useState<ReadonlyMap<string, Attempt>>(new Map());
  useLayoutEffect(() => { blockedNow.current = blocked; }, [blocked]);

  function remember(id: string, attempt: Attempt) {
    attempts.current.set(id, attempt);
    setHistory(new Map(attempts.current));
  }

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
        if (before && before === attempts.current.get(current.id) &&
            before.stage !== 'sending' && before.stage !== 'installed' && before.stage !== 'declined') {
          const stage = reconcileFirmware(before.offer, state);
          if (stage !== before.stage) remember(current.id, { ...before, stage });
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
  }, [link]);

  const previous = id ? history.get(id) : undefined;
  const current = read?.link === link ? read : undefined;
  const state = current?.state;
  const offer = state && previous?.stage !== 'sending' ? lanFirmwareOffer(state, previous?.offer.ticket) : undefined;

  async function install(confirmed: LanFirmwareOffer) {
    if (!link?.active() || blockedNow.current) return false;
    const fetched = latest.current;
    const prior = attempts.current.get(link.id);
    const candidate = fetched?.link === link && fetched.state && lanFirmwareOffer(fetched.state, prior?.offer.ticket);
    if (prior?.stage === 'sending' || !candidate || candidate.ticket !== confirmed.ticket || candidate.version !== confirmed.version) return false;

    // Claim synchronously, before yielding to the shared queue. All later traffic is GET only.
    remember(link.id, { offer: confirmed, stage: 'sending' });
    try {
      await link.installFirmware(encodeFirmwareTicket(confirmed.ticket));
      remember(link.id, { offer: confirmed, stage: 'accepted' });
    } catch (error) {
      const declined = error instanceof FirmwareHttpError && [400, 401, 404, 409].includes(error.status);
      remember(link.id, { offer: confirmed, stage: declined ? 'declined' : 'unconfirmed' });
    }
    return true;
  }

  return { connected: !!link, unsupported: current?.unsupported, state, error: current?.error, offer, attempt: previous, install };
}

function statePollDelay(stage: Attempt['stage'] | undefined) {
  return stage === 'sending' || stage === 'accepted' || stage === 'installing' || stage === 'restarting' ? 1500 : 5000;
}
