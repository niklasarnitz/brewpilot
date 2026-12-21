const ticketPattern = /^[0-9a-f]{32}$/;
const encoder = new TextEncoder();

export class FirmwareHttpError extends Error {
  readonly status: number;

  constructor(status: number) {
    super(`Firmware request failed (HTTP ${status})`);
    this.status = status;
  }
}

function bounded(value: unknown, limit: number): value is string {
  return typeof value === 'string' && encoder.encode(value).length <= limit;
}

function ticket(value: unknown): value is string {
  return typeof value === 'string' && value.length === 32 && ticketPattern.test(value);
}

function uint32(value: unknown): value is number {
  return typeof value === 'number' && Number.isInteger(value) && value >= 0 && value <= 0xffffffff;
}

export function decodeLanFirmware(bytes: Uint8Array) {
  if (bytes.length > 4096) throw new Error('Firmware reply too large');
  const raw = JSON.parse(new TextDecoder('utf-8', { fatal: true }).decode(bytes));
  if (!raw || typeof raw !== 'object') throw new Error('Invalid firmware status');
  const { installed_version, latest_version, release_summary, release_url, phase,
    update_percentage, ready, check_failed, install_result, ticket: offer, request_id,
    boot_id, boot_confirmed } = raw as Record<string, unknown>;
  if (!bounded(installed_version, 96) || !bounded(latest_version, 96) || !bounded(release_summary, 255) ||
      typeof release_url !== 'string' || !/^[\x20-\x7e]{0,100}$/u.test(release_url) ||
      (phase !== 'idle' && phase !== 'checking' && phase !== 'installing' && phase !== 'restarting') ||
      (update_percentage !== null && (typeof update_percentage !== 'number' || !Number.isInteger(update_percentage) ||
        update_percentage < 0 || update_percentage > 100)) ||
      typeof ready !== 'boolean' || typeof check_failed !== 'boolean' ||
      typeof install_result !== 'number' || !Number.isInteger(install_result) || install_result < 0 || install_result > 255 ||
      (offer !== null && !ticket(offer)) || (request_id !== null && !ticket(request_id)) ||
      (boot_id !== undefined && !uint32(boot_id)) || (boot_confirmed !== undefined && typeof boot_confirmed !== 'boolean')) {
    throw new Error('Invalid firmware status');
  }
  return { installed: installed_version, latest: latest_version, summary: release_summary, phase,
    percentage: update_percentage, ready, checkFailed: check_failed, result: install_result, ticket: offer, requestId: request_id,
    bootId: boot_id, bootConfirmed: boot_confirmed };
}

export type LanFirmwareStatus = ReturnType<typeof decodeLanFirmware>;

export function lanFirmwareOffer(state: LanFirmwareStatus, previousTicket?: string) {
  if (state.phase !== 'idle' || !state.ready || !state.ticket || state.ticket === previousTicket ||
      !state.latest || state.latest === state.installed) return;
  return { version: state.latest, ticket: state.ticket };
}

export type LanFirmwareOffer = NonNullable<ReturnType<typeof lanFirmwareOffer>>;

export function encodeFirmwareTicket(value: string) {
  if (!ticket(value)) throw new Error('Invalid firmware ticket');
  return encoder.encode(value);
}

export type LanFirmwareAttempt = {
  id: string;
  offer: LanFirmwareOffer;
  startedAt: number;
  bootId?: number;
  installedBefore: string;
  admitted: boolean;
  stage: 'sending' | 'accepted' | 'unconfirmed' | 'installing' | 'restarting' | 'booted' | 'installed' | 'failed' | 'declined';
};

function pending({ stage }: LanFirmwareAttempt) {
  return stage !== 'sending' && stage !== 'failed' && stage !== 'installed' && stage !== 'declined';
}

export function reconcileFirmware(attempt: LanFirmwareAttempt, state: LanFirmwareStatus): LanFirmwareAttempt {
  if (!pending(attempt)) return attempt;
  const matched = state.requestId === attempt.offer.ticket;
  const admitted = attempt.admitted || matched;
  let stage: LanFirmwareAttempt['stage'] = 'unconfirmed';
  if (state.installed === attempt.offer.version) {
    stage = state.bootConfirmed ? 'installed' : 'booted';
  } else if (matched) {
    if (state.phase === 'restarting' || state.result === 10) stage = 'restarting';
    else if (state.phase === 'installing' || state.result === 0) stage = 'installing';
    else stage = 'failed';
  } else if (admitted && state.requestId === null && state.bootConfirmed && state.installed === attempt.installedBefore &&
    attempt.bootId !== undefined && state.bootId !== undefined && state.bootId !== attempt.bootId) {
    // A confirmed new boot is still running the old image. Missing replies alone never prove failure.
    stage = 'failed';
  }
  return stage === attempt.stage && admitted === attempt.admitted ? attempt : { ...attempt, stage, admitted };
}

export function reconcileFirmwareFromBle(attempt: LanFirmwareAttempt, info: { id?: string; firmware: string; infoReadAt: number }): LanFirmwareAttempt {
  if (!pending(attempt) || attempt.stage === 'booted' || info.id !== attempt.id || info.infoReadAt <= attempt.startedAt ||
    info.firmware !== attempt.offer.version) return attempt;
  return { ...attempt, stage: 'booted' };
}
