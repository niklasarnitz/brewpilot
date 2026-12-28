import { useCallback, useState } from 'react';
import { changedFields, discardEdits, fillField, mergeStored, typeField, type Owners, type Parse } from '@/lib/edits';

// Holds what is typed on a page against the stored values. While those are unavailable, the last ones stay.
export function useEdits<K extends string>(stored: Readonly<Record<K, string>>, parse: Parse<K>, unavailable = false,
  owners?: Owners<NoInfer<K>>) {
  const [state, setState] = useState(() => mergeStored(undefined, stored, parse));
  const known = Object.keys(stored).every((key) => key in state);
  const edits = unavailable && known ? state : mergeStored(state, stored, parse, owners);
  // Derived from the previous render, as React recommends instead of an effect.
  if (edits !== state) setState(edits);

  const changed = changedFields(edits, parse);
  const type = useCallback((key: K, text: string) => setState((old) => typeField(old, key, text)), []);
  const fill = useCallback((key: K, text: string) => setState((old) => fillField(old, key, text)), []);
  const discard = useCallback(() => setState(discardEdits), []);

  return {
    changed,
    valid: changed.every((key) => parse(key, edits[key].draft) !== undefined),
    text: (key: K) => edits[key].draft,
    stored: (key: K) => edits[key].stored,
    // Typed text was dropped, see mergeStored.
    dropped: (key: K) => !!edits[key].dropped,
    // React key of a field.
    id: (key: K) => `${key}:${edits[key].version}`,
    input: (key: K) => ({ defaultValue: edits[key].draft, onChangeText: (text: string) => type(key, text) }),
    fill,
    discard,
  };
}
