import { afterEach, test, vi } from 'vitest';
import { changedFields, discardEdits, type Edits, mergeStored, typeField } from '@/lib/edits';
import { createLeaveGuard, type GuardedPage } from '@/lib/leave-guard';
import { assert } from '@/test/assert';

afterEach(() => { vi.useRealTimers(); });

type Question = Parameters<Parameters<typeof createLeaveGuard>[0]>[0];
const parse = (_key: string, value: string) => value;

function setup(state: Partial<GuardedPage> = {}) {
  const log: string[] = [];
  const questions: Question[] = [];
  const guard = createLeaveGuard((question) => questions.push(question));
  const page: GuardedPage = {
    changed: true, saving: false, blocked: undefined,
    save: async () => { log.push('save'); return true; },
    discard: () => log.push('discard'),
    ...state,
  };
  guard.show('page', page);
  return { guard, page, log, questions, go: () => log.push('left') };
}
const settled = () => new Promise((resolve) => setImmediate(resolve));

test('a page without unsaved input is left at once', () => {
  const { guard, log, questions, go } = setup({ changed: false });
  guard.leave(go);
  assert.deepStrictEqual([log, questions], [['left'], []]);
});

test('unsaved input asks, and Stay changes nothing', () => {
  const { guard, log, questions, go } = setup();
  guard.leave(go);
  assert.strictEqual(questions.length, 1);
  assert.deepStrictEqual(log, []);
});

test('Discard drops the input before leaving', () => {
  const { guard, log, questions, go } = setup();
  guard.leave(go);
  questions[0].discard();
  assert.deepStrictEqual(log, ['discard', 'left']);
});

test('Save leaves only once the machine confirmed', async () => {
  const saved = setup();
  saved.guard.leave(saved.go);
  assert.exists(saved.questions[0].save);
  saved.questions[0].save();
  await settled();
  assert.deepStrictEqual(saved.log, ['save', 'discard', 'left']);

  const failed = setup({ save: async () => false });
  failed.guard.leave(failed.go);
  assert.exists(failed.questions[0].save);
  failed.questions[0].save();
  await settled();
  assert.deepStrictEqual(failed.log, []);
  // A later save must not leave the page for the abandoned attempt.
  failed.guard.show('page', { ...failed.page, save: async () => true });
  await failed.guard.save('page');
  assert.deepStrictEqual(failed.log, ['discard']);
});

test('a confirmed network save clears typed passwords through discard; a failed save keeps them', async () => {
  for (const confirmed of [true, false]) {
    const stored = { ssid: 'Home', wifiPassword: '', mqttPassword: '' };
    let edits: Edits<keyof typeof stored> = mergeStored(undefined, stored, parse);
    edits = typeField<keyof typeof stored>(edits, 'wifiPassword', 'wifi-secret');
    edits = typeField<keyof typeof stored>(edits, 'mqttPassword', 'broker-secret');
    let discards = 0;
    const { guard } = setup({
      save: async () => confirmed,
      discard() { edits = discardEdits(edits); discards++; },
    });
    await guard.save('page');
    assert.strictEqual(edits.wifiPassword.draft, confirmed ? '' : 'wifi-secret');
    assert.strictEqual(edits.mqttPassword.draft, confirmed ? '' : 'broker-secret');
    assert.deepStrictEqual(changedFields(edits, parse), confirmed ? [] : ['wifiPassword', 'mqttPassword']);
    assert.strictEqual(discards, confirmed ? 1 : 0);
    assert.strictEqual(edits.wifiPassword.version, confirmed ? 1 : 0);
    assert.strictEqual(edits.mqttPassword.version, confirmed ? 1 : 0);
  }
});

test('Save is not offered while it is impossible, and not sent if that changes meanwhile', async () => {
  const busy = setup({ blocked: 'busy' });
  busy.guard.leave(busy.go);
  assert.strictEqual(busy.questions[0].save, undefined);
  assert.strictEqual(busy.questions[0].blocked, 'busy');

  const later = setup();
  later.guard.leave(later.go);
  later.guard.show('page', { ...later.page, blocked: 'busy' });
  assert.exists(later.questions[0].save);
  later.questions[0].save();
  await settled();
  assert.deepStrictEqual(later.log, []);
});

test('leaving during a write waits for it and then leaves once', async () => {
  const { guard, page, log, questions, go } = setup();
  const write = Promise.withResolvers<boolean>();
  guard.show('page', { ...page, save: () => write.promise });
  const saving = guard.save('page');
  guard.show('page', { ...page, saving: true, save: () => write.promise });
  guard.leave(() => log.push('first'));
  guard.leave(go);
  assert.deepStrictEqual([log, questions], [[], []]);
  write.resolve(true);
  await saving;
  assert.deepStrictEqual(log, ['discard', 'left']);
});

test('a second attempt to leave is ignored until the question is answered', () => {
  for (const answer of ['stay', 'discard', 'save'] as const) {
    const { guard, questions, go } = setup();
    guard.leave(go);
    guard.leave(go);
    assert.strictEqual(questions.length, 1);
    const act = questions[0][answer];
    assert.exists(act);
    act();
    guard.leave(go);
    assert.strictEqual(questions.length, 2, answer);
  }
});

test('another write such as Forget network holds the page until it is confirmed', async () => {
  for (const confirmed of [true, false]) {
    const { guard, page, log, questions, go } = setup();
    const write = Promise.withResolvers<boolean>();
    guard.show('page', { ...page, changed: false, saving: true });
    const running = guard.run(() => write.promise);
    guard.leave(go);
    assert.deepStrictEqual([log, questions], [[], []]);
    write.resolve(confirmed);
    await running;
    assert.deepStrictEqual(log, confirmed ? ['left'] : []);
  }
});

test('a failed write keeps the page open', async () => {
  const { guard, page, log, go } = setup();
  const write = Promise.withResolvers<boolean>();
  guard.show('page', { ...page, saving: true, save: () => write.promise });
  const saving = guard.save('page');
  guard.leave(go);
  write.resolve(false);
  await saving;
  assert.deepStrictEqual(log, []);
});

test('the tabs learn when input becomes unsaved, saved or its page closes', () => {
  const guard = createLeaveGuard(() => {});
  const seen: boolean[] = [];
  const stop = guard.subscribe(() => seen.push(guard.active()));
  const clean = { changed: false, saving: false, save: async () => true, discard: () => {} };
  guard.show('a', clean);
  guard.show('b', clean);
  guard.show('a', { ...clean, changed: true });
  // An unchanged page in the background does not hide the other one's input.
  guard.show('b', clean);
  guard.show('a', { ...clean, changed: true });
  assert.deepStrictEqual(seen, [true]);
  guard.remove('a');
  assert.deepStrictEqual(seen, [true, false]);
  stop();
  guard.show('b', { ...clean, saving: true });
  assert.deepStrictEqual(seen, [true, false]);
});

test('a question that never showed does not hold the page forever', () => {
  vi.useFakeTimers({ toFake: ['Date'] });
  const { guard, questions, go } = setup();
  guard.leave(go);
  vi.advanceTimersByTime(999);
  guard.leave(go);
  assert.strictEqual(questions.length, 1);
  vi.advanceTimersByTime(1);
  guard.leave(go);
  assert.strictEqual(questions.length, 2);
});
