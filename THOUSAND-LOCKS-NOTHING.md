# A first deposit of 1000 and 1000 locks nothing

The first LP mints `isqrt(amountA * amountB) - 1000`, and the call is refused when that root is `1000` or less.

| Deposit | Root | Result |
| --- | --- | --- |
| `1000` and `1000` | `1000` | refused |
| `1001` and `1001` | `1001` | mints `1`, total shares `1001` |

The `1000` that stay locked are inside the second row. They are not created by the first row, because that row never opens the pool.

A balanced pool of `10000` and `10000` at a fee of `0`:

| Input | Output |
| --- | --- |
| `10000` | `5000` |
| `20000` | `6666` |

`2 * 5000` is `10000`, not `6666`. Doubling the input does not double the output. A fee of `0` is allowed by this mirror. It is not a deployed pool.
