type Field = Readonly<{ draft: string; dropped?: boolean; stored: string; version: number }>;

// The text of a page's fields next to what the machine stores.
export type Edits<K extends string> = Readonly<Record<K, Field>>;
// Fields whose typed text belongs to the values of others, like a password to its network.
export type Owners<K extends string> = Readonly<Partial<Record<K, readonly K[]>>>;
// The value a text stands for, or undefined if it is not valid.
export type Parse<K extends string> = (key: K, text: string) => unknown;

function mapFields<K extends string>(keys: K[], field: (key: K) => Field) {
  return Object.fromEntries(keys.map((key) => [key, field(key)])) as Edits<K>;
}

const keysOf = <K extends string>(fields: Readonly<Record<K, unknown>>) => Object.keys(fields) as K[];

// Invalid input is a change too. Another spelling of the stored value is not.
function isChanged<K extends string>(key: K, { stored, draft }: Field, parse: Parse<K>) {
  if (draft === stored) return false;
  const value = parse(key, draft);
  return value === undefined || value !== parse(key, stored);
}

export function changedFields<K extends string>(edits: Edits<K>, parse: Parse<K>) {
  return keysOf(edits).filter((key) => isChanged(key, edits[key], parse));
}

// The fields are uncontrolled, so a new version remounts one whose text was not typed.
export function fillField<K extends string>(edits: Edits<K>, key: K, draft: string): Edits<K> {
  const { stored, version } = edits[key];
  return { ...edits, [key]: { stored, draft, version: version + 1 } };
}

export function typeField<K extends string>(edits: Edits<K>, key: K, draft: string): Edits<K> {
  return { ...edits, [key]: { ...edits[key], draft, dropped: false } };
}

// Takes over newly read values. Unsaved input stays, even if the stored value changed as well.
// It is dropped only if one of its owners now has another value.
export function mergeStored<K extends string>(edits: Edits<K> | undefined, stored: Readonly<Record<K, string>>, parse: Parse<K>,
  owners?: Owners<NoInfer<K>>) {
  const keys = keysOf(stored);
  if (edits && keys.every((key) => edits[key]?.stored === stored[key])) return edits;
  const merged = mapFields(keys, (key) => {
    const next = { stored: stored[key], draft: stored[key], version: 0 };
    const old = edits?.[key];
    if (!old) return next;
    const unsaved = isChanged(key, old, parse) && isChanged(key, { ...old, stored: next.stored }, parse);
    if (unsaved || old.draft === next.draft) return { ...old, stored: next.stored };
    return { ...next, version: old.version + 1 };
  });
  if (!edits) return merged;
  return mapFields(keys, (key) => {
    const field = merged[key];
    const moved = owners?.[key]?.some((owner) => parse(owner, edits[owner].draft) !== parse(owner, merged[owner].draft));
    if (!moved || !isChanged(key, field, parse)) return field;
    return { stored: field.stored, draft: field.stored, version: field.version + 1, dropped: true };
  });
}

export function discardEdits<K extends string>(edits: Edits<K>) {
  return mapFields(keysOf(edits), (key) => {
    const { stored, draft, version } = edits[key];
    return draft === stored ? { stored, draft, version } : { stored, draft: stored, version: version + 1 };
  });
}
