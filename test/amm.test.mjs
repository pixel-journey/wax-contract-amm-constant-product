import test from "node:test";
import assert from "node:assert/strict";
import { addLiquidity, executeSwap, removeLiquidity, MINIMUM_LIQUIDITY } from "../src/amm.mjs";

test("initial liquidity locks MINIMUM_LIQUIDITY and preserves ratio", () => {
  const empty = { reserveA: 0n, reserveB: 0n, totalLp: 0n, feeBps: 30n };
  const { pool, mintedLp } = addLiquidity(empty, 1_000_000n, 4_000_000n, 1n);
  assert.equal(pool.totalLp, 2_000_000n);
  assert.equal(mintedLp, 2_000_000n - MINIMUM_LIQUIDITY);
});

test("swap preserves x * y >= k and enforces min_out slippage guard", () => {
  const base = { reserveA: 100_000_00000000n, reserveB: 50_000_00000000n, totalLp: 70_710_67811865n, feeBps: 30n };
  const res = executeSwap(base, true, 1_000_00000000n, 490_00000000n);
  assert.ok(res.newK >= res.oldK, "k must not decrease");
  assert.ok(res.amountOut >= 490_00000000n);

  assert.throws(
    () => executeSwap(base, true, 1_000_00000000n, res.amountOut + 1n),
    /slippage limit exceeded/
  );
});

test("128-bit scale reserves do not overflow and removeLiquidity cannot drain locked shares", () => {
  const large = { reserveA: 10_000_000_00000000n, reserveB: 10_000_000_00000000n, totalLp: 10_000_000_00000000n, feeBps: 30n };
  const swapped = executeSwap(large, false, 250_000_00000000n, 1n);
  assert.ok(swapped.newK > swapped.oldK);

  const burned = removeLiquidity(swapped.pool, 1_000_000_00000000n, 1n, 1n);
  assert.ok(burned.outA > 0n && burned.outB > 0n);

  assert.throws(
    () => removeLiquidity(burned.pool, burned.pool.totalLp, 0n, 0n),
    /cannot drain locked minimum liquidity/
  );
});
