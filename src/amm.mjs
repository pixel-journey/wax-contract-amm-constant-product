export const BPS_DENOM = 10000n;
export const MINIMUM_LIQUIDITY = 1000n;

export function isqrt(n) {
  if (n < 0n) throw new Error("negative sqrt");
  if (n === 0n) return 0n;
  let x = n;
  let y = (x + 1n) >> 1n;
  while (y < x) {
    x = y;
    y = (x + n / x) >> 1n;
  }
  return x;
}

export function quoteSwap(reserveIn, reserveOut, amountIn, feeBps = 30n) {
  if (reserveIn <= 0n || reserveOut <= 0n) throw new Error("empty reserves");
  if (amountIn <= 0n) throw new Error("amountIn must be positive");
  if (feeBps < 0n || feeBps > 1000n) throw new Error("invalid feeBps");

  const amountInEff = amountIn * (BPS_DENOM - feeBps);
  const numerator = amountInEff * reserveOut;
  const denominator = reserveIn * BPS_DENOM + amountInEff;
  const amountOut = numerator / denominator;
  if (amountOut <= 0n || amountOut >= reserveOut) throw new Error("output out of bounds");
  return amountOut;
}

export function executeSwap(pool, isA, amountIn, minOut) {
  const reserveIn = isA ? pool.reserveA : pool.reserveB;
  const reserveOut = isA ? pool.reserveB : pool.reserveA;
  const amountOut = quoteSwap(reserveIn, reserveOut, amountIn, pool.feeBps);
  if (amountOut < minOut) throw new Error("slippage limit exceeded");

  const oldK = pool.reserveA * pool.reserveB;
  const nextA = isA ? pool.reserveA + amountIn : pool.reserveA - amountOut;
  const nextB = isA ? pool.reserveB - amountOut : pool.reserveB + amountIn;
  const newK = nextA * nextB;
  if (newK < oldK) throw new Error("constant-product invariant violated");

  return {
    pool: { ...pool, reserveA: nextA, reserveB: nextB },
    amountOut,
    oldK,
    newK,
  };
}

export function addLiquidity(pool, amountA, amountB, minLpOut = 1n) {
  if (amountA <= 0n || amountB <= 0n) throw new Error("amounts must be positive");
  let mintedLp = 0n;
  let nextTotalLp = pool.totalLp;

  if (pool.totalLp === 0n) {
    const root = isqrt(amountA * amountB);
    if (root <= MINIMUM_LIQUIDITY) throw new Error("initial liquidity below MINIMUM_LIQUIDITY");
    mintedLp = root - MINIMUM_LIQUIDITY;
    nextTotalLp = root;
  } else {
    const lpA = (amountA * pool.totalLp) / pool.reserveA;
    const lpB = (amountB * pool.totalLp) / pool.reserveB;
    mintedLp = lpA < lpB ? lpA : lpB;
    if (mintedLp <= 0n) throw new Error("zero LP minted");
    nextTotalLp = pool.totalLp + mintedLp;
  }

  if (mintedLp < minLpOut) throw new Error("below minLpOut");
  return {
    pool: {
      ...pool,
      reserveA: pool.reserveA + amountA,
      reserveB: pool.reserveB + amountB,
      totalLp: nextTotalLp,
    },
    mintedLp,
  };
}

export function removeLiquidity(pool, lpShares, minAOut = 1n, minBOut = 1n) {
  if (lpShares <= 0n) throw new Error("lpShares must be positive");
  if (pool.totalLp <= lpShares) throw new Error("cannot drain locked minimum liquidity");

  const outA = (lpShares * pool.reserveA) / pool.totalLp;
  const outB = (lpShares * pool.reserveB) / pool.totalLp;
  if (outA < minAOut || outB < minBOut) throw new Error("below min bounds");

  return {
    pool: {
      ...pool,
      reserveA: pool.reserveA - outA,
      reserveB: pool.reserveB - outB,
      totalLp: pool.totalLp - lpShares,
    },
    outA,
    outB,
  };
}
