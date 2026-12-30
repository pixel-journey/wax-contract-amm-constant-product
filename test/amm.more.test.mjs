import test from "node:test";
import assert from "node:assert/strict";
import { addLiquidity, quoteSwap } from "../src/amm.mjs";

const empty = { reserveA: 0n, reserveB: 0n, totalLp: 0n, feeBps: 30n };

test("1000 and 1000 is refused, and 1001 and 1001 mints 1", () => {
  assert.throws(() => addLiquidity(empty, 1000n, 1000n), /MINIMUM_LIQUIDITY/);
  const minted = addLiquidity(empty, 1001n, 1001n);
  assert.equal(minted.mintedLp, 1n);
  assert.equal(minted.pool.totalLp, 1001n);
});

test("twice the input is not twice the output", () => {
  assert.equal(quoteSwap(10000n, 10000n, 10000n, 0n), 5000n);
  assert.equal(quoteSwap(10000n, 10000n, 20000n, 0n), 6666n);
  assert.notEqual(6666n, 5000n * 2n);
});
