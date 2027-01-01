import { assert as vitestAssert } from 'vitest';

type Compare = <T>(actual: T, expected: NoInfer<T>, message?: string) => void;
type Compared = 'deepStrictEqual' | 'notStrictEqual' | 'strictEqual';

// Vitest's assert, but the actual value alone decides the type. Otherwise a wrong expected value widens it:
// deepStrictEqual([1], ['1']) would compare two (number | string)[].
export const assert: Omit<Chai.AssertStatic, Compared> & Record<Compared, Compare> = vitestAssert;
