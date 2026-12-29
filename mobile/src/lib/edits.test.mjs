import assert from 'node:assert/strict';
import test from 'node:test';
import { changedFields, discardEdits, fillField, mergeStored, typeField } from '@/lib/edits';

const parse = (key, text) => {
  if (key === 'name') return text;
  return /^\d+$/.test(text) ? Number(text) : undefined;
};
const lungo = { pump: '5000', name: 'Lungo' };
const start = (stored = lungo) => mergeStored(undefined, stored, parse);
const drafts = (edits) => Object.fromEntries(Object.entries(edits).map(([key, { draft }]) => [key, draft]));

test('only a real change counts, and changing it back undoes it', () => {
  let edits = start();
  assert.deepEqual(changedFields(edits, parse), []);
  edits = typeField(edits, 'pump', '6000');
  assert.deepEqual(changedFields(edits, parse), ['pump']);
  assert.deepEqual(changedFields(typeField(edits, 'pump', '5000'), parse), []);
  assert.deepEqual(changedFields(typeField(edits, 'pump', '05000'), parse), []);
});

test('empty and invalid input is unsaved input, an empty stored value is not', () => {
  assert.deepEqual(changedFields(typeField(start(), 'pump', ''), parse), ['pump']);
  assert.deepEqual(changedFields(typeField(start(), 'pump', 'x'), parse), ['pump']);
  assert.deepEqual(changedFields(start({ pump: '', name: '' }), parse), []);
});

test('newly read values replace only fields without unsaved input', () => {
  const edits = typeField(start(), 'pump', '6000');
  const merged = mergeStored(edits, { pump: '7000', name: 'Espresso' }, parse);
  assert.deepEqual(drafts(merged), { pump: '6000', name: 'Espresso' });
  assert.deepEqual(changedFields(merged, parse), ['pump']);
  // The kept field is not remounted, the replaced one is.
  assert.equal(merged.pump.version, edits.pump.version);
  assert.notEqual(merged.name.version, edits.name.version);
  assert.deepEqual(drafts(discardEdits(merged)), { pump: '7000', name: 'Espresso' });
});

test('a value read back as typed is saved, one that was not applied stays unsaved', () => {
  const edits = typeField(typeField(start(), 'pump', '06000'), 'name', 'Ristretto');
  const merged = mergeStored(edits, { pump: '6000', name: 'Lungo' }, parse);
  assert.deepEqual(drafts(merged), { pump: '6000', name: 'Ristretto' });
  assert.deepEqual(changedFields(merged, parse), ['name']);
});

test('reading the same values again changes nothing', () => {
  const edits = typeField(start(), 'pump', '6000');
  assert.equal(mergeStored(edits, { pump: '5000', name: 'Lungo' }, parse), edits);
});

test('a field that no longer exists takes its unsaved input with it', () => {
  const edits = typeField(typeField(start({ 'target:0': '250', name: '' }), 'target:0', '300'), 'name', 'Lungo');
  const merged = mergeStored(edits, { 'target:1': '', name: '' }, parse);
  assert.deepEqual(drafts(merged), { 'target:1': '', name: 'Lungo' });
});

const anyText = (_, value) => value;

test('a typed password is dropped if its network changes elsewhere, not if the network was typed too', () => {
  const owners = { password: ['ssid'] };
  const read = (edits, ssid) => mergeStored(edits, { ssid, password: '' }, anyText, owners);
  const typed = typeField(read(undefined, 'Home'), 'password', 'secret123');

  const dropped = read(typed, 'Other');
  assert.deepEqual([drafts(dropped), dropped.password.dropped], [{ ssid: 'Other', password: '' }, true]);
  assert.equal(typeField(dropped, 'password', 'n').password.dropped, false);
  assert.ok(!discardEdits(dropped).password.dropped);

  const own = read(typeField(typed, 'ssid', 'Cafe'), 'Other');
  assert.deepEqual([drafts(own), own.password.dropped], [{ ssid: 'Cafe', password: 'secret123' }, false]);
  // Reading back the own save keeps it as well.
  assert.equal(read(own, 'Cafe').password.draft, 'secret123');
});

test('filling and discarding remount a field, typing does not', () => {
  const typed = typeField(start(), 'pump', '6000');
  assert.equal(typed.pump.version, 0);
  assert.equal(fillField(typed, 'pump', '6100').pump.version, 1);
  const discarded = discardEdits(typed);
  assert.deepEqual([discarded.pump.draft, discarded.pump.version, discarded.name.version], ['5000', 1, 0]);
});
