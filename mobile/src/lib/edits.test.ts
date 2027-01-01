import { test } from 'vitest';
import { changedFields, discardEdits, type Edits, fillField, mergeStored, typeField } from '@/lib/edits';
import { assert } from '@/test/assert';

const parse = (key: string, text: string) => {
  if (key === 'name') return text;
  return /^\d+$/.test(text) ? Number(text) : undefined;
};
const lungo = { pump: '5000', name: 'Lungo' };
const start = (stored: Record<string, string> = lungo): Edits<string> => mergeStored(undefined, stored, parse);
const drafts = (edits: Edits<string>) => Object.fromEntries(Object.entries(edits).map(([key, { draft }]) => [key, draft]));

test('only a real change counts, and changing it back undoes it', () => {
  let edits = start();
  assert.deepStrictEqual(changedFields(edits, parse), []);
  edits = typeField(edits, 'pump', '6000');
  assert.deepStrictEqual(changedFields(edits, parse), ['pump']);
  assert.deepStrictEqual(changedFields(typeField(edits, 'pump', '5000'), parse), []);
  assert.deepStrictEqual(changedFields(typeField(edits, 'pump', '05000'), parse), []);
});

test('empty and invalid input is unsaved input, an empty stored value is not', () => {
  assert.deepStrictEqual(changedFields(typeField(start(), 'pump', ''), parse), ['pump']);
  assert.deepStrictEqual(changedFields(typeField(start(), 'pump', 'x'), parse), ['pump']);
  assert.deepStrictEqual(changedFields(start({ pump: '', name: '' }), parse), []);
});

test('newly read values replace only fields without unsaved input', () => {
  const edits: Edits<string> = typeField(start(), 'pump', '6000');
  const merged = mergeStored(edits, { pump: '7000', name: 'Espresso' }, parse);
  assert.deepStrictEqual(drafts(merged), { pump: '6000', name: 'Espresso' });
  assert.deepStrictEqual(changedFields(merged, parse), ['pump']);
  // The kept field is not remounted, the replaced one is.
  assert.strictEqual(merged.pump.version, edits.pump.version);
  assert.notStrictEqual(merged.name.version, edits.name.version);
  assert.deepStrictEqual(drafts(discardEdits(merged)), { pump: '7000', name: 'Espresso' });
});

test('a value read back as typed is saved, one that was not applied stays unsaved', () => {
  const typed: Edits<string> = typeField(start(), 'pump', '06000');
  const edits: Edits<string> = typeField(typed, 'name', 'Ristretto');
  const merged = mergeStored(edits, { pump: '6000', name: 'Lungo' }, parse);
  assert.deepStrictEqual(drafts(merged), { pump: '6000', name: 'Ristretto' });
  assert.deepStrictEqual(changedFields(merged, parse), ['name']);
});

test('reading the same values again changes nothing', () => {
  const edits: Edits<string> = typeField(start(), 'pump', '6000');
  assert.strictEqual(mergeStored(edits, { pump: '5000', name: 'Lungo' }, parse), edits);
});

test('a field that no longer exists takes its unsaved input with it', () => {
  const typed: Edits<string> = typeField(start({ 'target:0': '250', name: '' }), 'target:0', '300');
  const edits: Edits<string> = typeField(typed, 'name', 'Lungo');
  const merged = mergeStored(edits, { 'target:1': '', name: '' }, parse);
  assert.deepStrictEqual(drafts(merged), { 'target:1': '', name: 'Lungo' });
});

const anyText = (_: string, value: string) => value;

test('a typed password is dropped if its network changes elsewhere, not if the network was typed too', () => {
  const owners = { password: ['ssid'] };
  const read = (edits: Edits<string> | undefined, ssid: string): Edits<string> => mergeStored(edits, { ssid, password: '' }, anyText, owners);
  const typed: Edits<string> = typeField(read(undefined, 'Home'), 'password', 'secret123');

  const dropped = read(typed, 'Other');
  assert.deepStrictEqual([drafts(dropped), dropped.password.dropped], [{ ssid: 'Other', password: '' }, true]);
  assert.strictEqual(typeField(dropped, 'password', 'n').password.dropped, false);
  assert.ok(!discardEdits(dropped).password.dropped);

  const own = read(typeField(typed, 'ssid', 'Cafe'), 'Other');
  assert.deepStrictEqual([drafts(own), own.password.dropped], [{ ssid: 'Cafe', password: 'secret123' }, false]);
  // Reading back the own save keeps it as well.
  assert.strictEqual(read(own, 'Cafe').password.draft, 'secret123');
});

test('filling and discarding remount a field, typing does not', () => {
  const typed: Edits<string> = typeField(start(), 'pump', '6000');
  assert.strictEqual(typed.pump.version, 0);
  assert.strictEqual(fillField(typed, 'pump', '6100').pump.version, 1);
  const discarded = discardEdits(typed);
  assert.deepStrictEqual([discarded.pump.draft, discarded.pump.version, discarded.name.version], ['5000', 1, 0]);
});
