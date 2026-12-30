# WAX Constant-Product AMM Contract (`x * y = k`)

An educational WAX / Antelope C++17 smart contract implementing a constant-product Automated Market Maker (`x * y = k`) with `__uint128_t` fee-on-input math, LP share accounting, minimum-liquidity locking, and user-enforced `min_out` slippage guards.

- **Status**: Educational example — **not deployed on WAX mainnet and not audited**.
- **Existing WAX primitives first**: For real swaps and liquidity provision on WAX, use established venues such as **Alcor** (`swap.alcor`) or **TacoSwap** (`swap.taco`) rather than deploying an unaudited custom AMM.

A first deposit of `1000` and `1000` is refused. `1001` and `1001` mints `1` share and locks `1000`. On a `10000`/`10000` pool with no fee, an input of `10000` returns `5000` and an input of `20000` returns `6666`. [THOUSAND-LOCKS-NOTHING.md](THOUSAND-LOCKS-NOTHING.md).

## What This Teaches

1. **Constant-Product Invariant (`x * y = k`)**: Every swap must satisfy `next_reserve_a * next_reserve_b >= reserve_a * reserve_b`. Because fees stay in the pool and output rounds down (`floor`), `k` monotonically increases with each trade.
2. **Fee-on-Input Formula in `__uint128_t`**:
   ```
   amount_in_eff = amount_in * (10000 - fee_bps)
   amount_out    = floor((amount_in_eff * reserve_out) / (reserve_in * 10000 + amount_in_eff))
   ```
   Widening to `__uint128_t` prevents `uint64_t` overflow on 8-decimal WAX tokens.
3. **Slippage Protection (`swap:<min_out>`)**: Regular user swaps are never auto-cancelled for "unprofitability" — they rely strictly on the user's own `min_out` floor.
4. **LP Share Minting & Inflation Guard**: The first liquidity provider mints `isqrt(a * b) - 1000`, permanently locking `MINIMUM_LIQUIDITY = 1000` shares so a malicious first depositor cannot inflate share price to trap later LPs.
5. **Notification Security & RAM Hygiene**: `on_transfer` checks `get_first_receiver()` against the configured token contracts, and `addliq` / `removeliq` erase zeroed rows to reclaim RAM.

## Worked Numerical Example

Suppose a pool holds `reserve_a = 100,000` and `reserve_b = 50,000` (`k = 5,000,000,000`) with `fee_bps = 30` (0.30%).
A trader sends `amount_in = 1,000` of Token A with memo `swap:490`:

- `amount_in_eff = 1,000 * 9,970 = 9,970,000`
- `numerator     = 9,970,000 * 50,000 = 498,500,000,000`
- `denominator   = 100,000 * 10,000 + 9,970,000 = 1,009,970,000`
- `amount_out    = floor(498,500,000,000 / 1,009,970,000) = 493`
- `493 >= 490` passes `min_out`.
- New reserves: `101,000` and `49,507`. New `k = 5,000,207,000 > 5,000,000,000`.

## Running Tests & Compilation

```bash
npm test
```

CI compiles `contracts/src/wax_amm_cp.cpp` deterministically with `waxteam/cdt:v5.0.3wax02-v4.1.0` via `pixel-journey/pixel-journey-standards`.

## Common Misconceptions

- **"A 0.30% fee means `amount_out` is simply `0.997 * (amount_in * reserve_out / reserve_in)`."** False. That ignores price impact (`+ amount_in_eff` in the denominator), which grows convexly with trade size.
- **"A pool automatically protects traders from bad execution."** False. Setting `min_out = 0` exposes a trader to arbitrary sandwich/slippage loss. Always compute a realistic `min_out` off-chain before signing.
- **"Impermanent loss only happens when a token's price drops."** False. Divergence loss occurs whenever the relative price ratio moves in *either* direction compared to holding the two tokens outside the pool.

## Security & Risks

- **Staged deposit griefing / refunds**: This educational contract keeps `deposits` minimal to focus on AMM math; a production contract should also provide a `canceldep(owner)` refund action so users can withdraw half-staged liquidity.
- **No oracle safety**: Spot prices from a single constant-product pool are trivially manipulable within one block; never use spot reserves as a lending price oracle.

## Read More

- [WAX Developer Docs — Smart Contracts](https://docs.wax.io/build/dapp-development/smart-contract-quickstart/)
- [Antelope CDT & Multi-Index Reference](https://docs.antelope.io/)

MIT — Pixel Journey
