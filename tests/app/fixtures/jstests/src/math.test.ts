import { describe, expect, it } from 'vitest';

describe('math', () => {
  it('adds 1.5', () => {
    expect(1.5 + 1).toBe(2.5);
  });

  it.skip('divides', () => {});
});
