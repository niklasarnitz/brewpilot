import assert from 'node:assert/strict';
import test from 'node:test';
import { createLeaveGuard } from '@/lib/leave-guard';

function setup(state = {}) {
  const log = [];
  const questions = [];
  const guard = createLeaveGuard((question) => questions.push(question));
  const page = {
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
  assert.deepEqual([log, questions], [['left'], []]);
});

test('unsaved input asks, and Stay changes nothing', () => {
  const { guard, log, questions, go } = setup();
  guard.leave(go);
  assert.equal(questions.length, 1);
  assert.deepEqual(log, []);
});

test('Discard drops the input before leaving', () => {
  const { guard, log, questions, go } = setup();
  guard.leave(go);
  questions[0].discard();
  assert.deepEqual(log, ['discard', 'left']);
});

test('Save leaves only once the machine confirmed', async () => {
  const saved = setup();
  saved.guard.leave(saved.go);
  saved.questions[0].save();
  await settled();
  assert.deepEqual(saved.log, ['save', 'discard', 'left']);

  const failed = setup({ save: async () => false });
  failed.guard.leave(failed.go);
  failed.questions[0].save();
  await settled();
  assert.deepEqual(failed.log, []);
  // A later save must not leave the page for the abandoned attempt.
  failed.guard.show('page', { ...failed.page, save: async () => true });
  await failed.guard.save('page');
  assert.deepEqual(failed.log, ['discard']);
});

test('Save is not offered while it is impossible, and not sent if that changes meanwhile', async () => {
  const busy = setup({ blocked: 'busy' });
  busy.guard.leave(busy.go);
  assert.equal(busy.questions[0].save, undefined);
  assert.equal(busy.questions[0].blocked, 'busy');

  const later = setup();
  later.guard.leave(later.go);
  later.guard.show('page', { ...later.page, blocked: 'busy' });
  later.questions[0].save();
  await settled();
  assert.deepEqual(later.log, []);
});

test('leaving during a write waits for it and then leaves once', async () => {
  const { guard, page, log, questions, go } = setup();
  const write = Promise.withResolvers();
  guard.show('page', { ...page, save: () => write.promise });
  const saving = guard.save('page');
  guard.show('page', { ...page, saving: true, save: () => write.promise });
  guard.leave(() => log.push('first'));
  guard.leave(go);
  assert.deepEqual([log, questions], [[], []]);
  write.resolve(true);
  await saving;
  assert.deepEqual(log, ['discard', 'left']);
});

test('a second attempt to leave is ignored until the question is answered', () => {
  for (const answer of ['stay', 'discard', 'save']) {
    const { guard, questions, go } = setup();
    guard.leave(go);
    guard.leave(go);
    assert.equal(questions.length, 1);
    questions[0][answer]();
    guard.leave(go);
    assert.equal(questions.length, 2, answer);
  }
});

test('another write such as Forget network holds the page until it is confirmed', async () => {
  for (const confirmed of [true, false]) {
    const { guard, page, log, questions, go } = setup();
    const write = Promise.withResolvers();
    guard.show('page', { ...page, changed: false, saving: true });
    const running = guard.run(() => write.promise);
    guard.leave(go);
    assert.deepEqual([log, questions], [[], []]);
    write.resolve(confirmed);
    await running;
    assert.deepEqual(log, confirmed ? ['left'] : []);
  }
});

test('a failed write keeps the page open', async () => {
  const { guard, page, log, go } = setup();
  const write = Promise.withResolvers();
  guard.show('page', { ...page, saving: true, save: () => write.promise });
  const saving = guard.save('page');
  guard.leave(go);
  write.resolve(false);
  await saving;
  assert.deepEqual(log, []);
});

test('the tabs learn when input becomes unsaved, saved or its page closes', () => {
  const guard = createLeaveGuard(() => {});
  const seen = [];
  const stop = guard.subscribe(() => seen.push(guard.active()));
  const clean = { changed: false, saving: false, save: async () => true, discard: () => {} };
  guard.show('a', clean);
  guard.show('b', clean);
  guard.show('a', { ...clean, changed: true });
  // An unchanged page in the background does not hide the other one's input.
  guard.show('b', clean);
  guard.show('a', { ...clean, changed: true });
  assert.deepEqual(seen, [true]);
  guard.remove('a');
  assert.deepEqual(seen, [true, false]);
  stop();
  guard.show('b', { ...clean, saving: true });
  assert.deepEqual(seen, [true, false]);
});

test('a question that never showed does not hold the page forever', (t) => {
  t.mock.timers.enable({ apis: ['Date'] });
  const { guard, questions, go } = setup();
  guard.leave(go);
  t.mock.timers.tick(999);
  guard.leave(go);
  assert.equal(questions.length, 1);
  t.mock.timers.tick(1);
  guard.leave(go);
  assert.equal(questions.length, 2);
});
