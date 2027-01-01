import type { ContextType, ReactNode } from 'react';
import { renderToStaticMarkup } from 'react-dom/server';
import { test, vi } from 'vitest';
import Dashboard from '@/app/index';
import { decode } from '@/ble/protocol';
import { MachineContext, type Session } from '@/context/machine';
import { assert } from '@/test/assert';

// Renders the Machine tab without native modules.
type Fake<Module> = Partial<Record<keyof Module, unknown>>;

function childrenOnly({ children }: Readonly<{ children?: ReactNode }>) {
  return <>{children}</>;
}

vi.mock('react-native', () => ({ View: childrenOnly }) satisfies Fake<typeof import('react-native')>);
vi.mock(import('@/components/dose-name'), () => ({ DoseName: ({ name }) => <>{name}</> }));
vi.mock(import('@/components/machine/group-card'), () => ({ GroupCard: () => <></> }));
vi.mock(import('@/components/machine/live-shot'), () => ({ LiveShot: () => <></> }));
vi.mock(import('@/components/machine/scale-status'), () => ({ ScaleStatus: () => <></> }));
vi.mock(import('@/components/machine/tab-header'), () => ({ TabPage: childrenOnly }));
vi.mock(import('@/components/shot-chart'), () => ({ ShotChart: () => <>chart</> }));
vi.mock(import('@/components/ui/card'), () => ({ Card: childrenOnly }));
vi.mock(import('@/components/ui/close-button'), () => ({ CloseButton: () => <></> }));
vi.mock(import('@/components/ui/row'), () => ({ LinkRow: () => <></>, Row: () => <></>, Rows: childrenOnly }));
vi.mock(import('@/components/ui/text'), () => ({ Text: childrenOnly }));
vi.mock(import('@/hooks/use-large-text'), () => ({ useLargeText: () => false }));

const snapshot = decode(Uint8Array.of(2, 0, 7, 7, 0, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0, 42, 0, 0, 0));

type FinishedShot = Session['finishedShots'][number];

function show(shot: Partial<FinishedShot>) {
  const finished: FinishedShot = { button: 0, closed: false, curve: [], group: 1, key: '1:1', seconds: 25, start: 0, ...shot };
  const session: Partial<ContextType<typeof MachineContext>> = {
    snapshot, pulls: [], washPhases: [], live: [], shots: [], finishedShots: [finished], closeFinishedShot: () => {},
    check: { faults: {}, additions: 0, recheck: () => {} },
  };
  return renderToStaticMarkup(<MachineContext value={session as ContextType<typeof MachineContext>}><Dashboard /></MachineContext>);
}

test('the last shot shows its weight and chart, or its pulses if no scale weighed it', () => {
  const weighed = show({ curve: [{ t: 0, grams: 0, pulses: 0 }, { t: 25_000, grams: 36.2, pulses: 134 }] });
  assert.match(weighed, /25\.0 s.*36\.2 g.*chart/);
  const unweighed = show({ curve: [{ t: 0, grams: null, pulses: 0 }, { t: 25_000, grams: null, pulses: 134 }] });
  assert.match(unweighed, /25\.0 s.*134 pulses/);
  assert.notMatch(unweighed, / g\b|chart/);
  assert.notMatch(show({ closed: true }), /Last shot/);
});
