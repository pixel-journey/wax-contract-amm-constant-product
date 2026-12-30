#include <eosio/action.hpp>
#include <eosio/asset.hpp>
#include <eosio/eosio.hpp>
#include <eosio/singleton.hpp>
#include <algorithm>
#include <string>
#include <tuple>

using namespace eosio;

/**
 * Educational Constant-Product AMM (x * y = k) contract for WAX / Antelope.
 *
 * Teaches:
 * - Constant-product invariant (x * y = k) with fee-on-input math in __uint128_t
 * - User-supplied min_out slippage protection on every swap (normal swaps rely on min_out)
 * - LP share minting: floor(isqrt(a * b)) - MINIMUM_LIQUIDITY on first deposit,
 *   min(floor(a * S / R_a), floor(b * S / R_b)) on subsequent deposits
 * - Two-step deposit buffer for adding paired liquidity via [[eosio::on_notify("*::transfer")]]
 * - Strict get_first_receiver() verification against both pool token contracts
 * - RAM hygiene: erasing zero-balance deposit and LP rows
 *
 * Educational example — not deployed on mainnet and not audited.
 * For live trading on WAX, prefer established liquidity venues such as Alcor (swap.alcor) or TacoSwap (swap.taco).
 */
CONTRACT wax_amm_cp : public contract {
public:
    using contract::contract;

    static constexpr uint64_t BPS_DENOM = 10000ULL;
    static constexpr uint64_t MAX_FEE_BPS = 1000ULL; // 10% educational cap
    static constexpr uint64_t MINIMUM_LIQUIDITY = 1000ULL;

    struct [[eosio::table]] pool_state {
        name token_a_contract;
        symbol token_a_symbol;
        name token_b_contract;
        symbol token_b_symbol;
        uint64_t reserve_a = 0;
        uint64_t reserve_b = 0;
        uint64_t total_lp = 0;
        uint64_t fee_bps = 30; // 0.30%
        bool paused = false;
    };

    struct [[eosio::table]] lp_row {
        name owner;
        uint64_t shares = 0;

        uint64_t primary_key() const { return owner.value; }
    };

    struct [[eosio::table]] deposit_row {
        name owner;
        uint64_t amount_a = 0;
        uint64_t amount_b = 0;

        uint64_t primary_key() const { return owner.value; }
    };

    using pool_singleton = singleton<"pool"_n, pool_state>;
    using lp_table = multi_index<"lpshares"_n, lp_row>;
    using deposits_table = multi_index<"deposits"_n, deposit_row>;

    [[eosio::action]]
    void initpool(
        const name& token_a_contract,
        const symbol& token_a_symbol,
        const name& token_b_contract,
        const symbol& token_b_symbol,
        uint64_t fee_bps
    ) {
        require_auth(get_self());
        check(is_account(token_a_contract), "token_a contract does not exist");
        check(is_account(token_b_contract), "token_b contract does not exist");
        check(token_a_symbol.is_valid() && token_b_symbol.is_valid(), "invalid token symbol");
        check(
            !(token_a_contract == token_b_contract && token_a_symbol == token_b_symbol),
            "pool tokens must be distinct"
        );
        check(fee_bps <= MAX_FEE_BPS, "fee_bps exceeds cap");

        pool_singleton ps(get_self(), get_self().value);
        check(!ps.exists(), "pool already initialized");

        pool_state p{};
        p.token_a_contract = token_a_contract;
        p.token_a_symbol = token_a_symbol;
        p.token_b_contract = token_b_contract;
        p.token_b_symbol = token_b_symbol;
        p.fee_bps = fee_bps;
        ps.set(p, get_self());
    }

    [[eosio::action]]
    void setpaused(bool paused) {
        require_auth(get_self());
        pool_singleton ps(get_self(), get_self().value);
        check(ps.exists(), "pool not initialized");
        auto p = ps.get();
        p.paused = paused;
        ps.set(p, get_self());
    }

    // Supported memos:
    //   "deposit"        -> stages token A or B in deposits table for addliq()
    //   "swap:<min_out>" -> executes constant-product swap with user slippage guard (integer base units)
    [[eosio::on_notify("*::transfer")]]
    void on_transfer(const name& from, const name& to, const asset& quantity, const std::string& memo) {
        if (from == get_self() || to != get_self()) return;

        pool_singleton ps(get_self(), get_self().value);
        check(ps.exists(), "pool not initialized");
        auto p = ps.get();
        check(!p.paused, "pool is paused");
        check(quantity.amount > 0, "transfer amount must be positive");

        const name tk = get_first_receiver();
        const bool is_a = (tk == p.token_a_contract && quantity.symbol == p.token_a_symbol);
        const bool is_b = (tk == p.token_b_contract && quantity.symbol == p.token_b_symbol);
        check(is_a || is_b, "unexpected token contract or symbol");

        const uint64_t amount_in = static_cast<uint64_t>(quantity.amount);

        if (memo == "deposit") {
            deposits_table deps(get_self(), get_self().value);
            auto it = deps.find(from.value);
            if (it == deps.end()) {
                deps.emplace(get_self(), [&](auto& d) {
                    d.owner = from;
                    d.amount_a = is_a ? amount_in : 0;
                    d.amount_b = is_b ? amount_in : 0;
                });
            } else {
                deps.modify(it, same_payer, [&](auto& d) {
                    if (is_a) {
                        check(d.amount_a <= static_cast<uint64_t>(asset::max_amount) - amount_in, "deposit_a overflow");
                        d.amount_a += amount_in;
                    } else {
                        check(d.amount_b <= static_cast<uint64_t>(asset::max_amount) - amount_in, "deposit_b overflow");
                        d.amount_b += amount_in;
                    }
                });
            }
            return;
        }

        const std::string prefix = "swap:";
        check(memo.size() > prefix.size() && memo.compare(0, prefix.size(), prefix) == 0, "memo must be 'deposit' or 'swap:<min_out>'");
        const uint64_t min_out = parse_uint64(memo.substr(prefix.size()));

        check(p.reserve_a > 0 && p.reserve_b > 0, "pool has no liquidity");

        const uint64_t reserve_in = is_a ? p.reserve_a : p.reserve_b;
        const uint64_t reserve_out = is_a ? p.reserve_b : p.reserve_a;
        check(reserve_in <= static_cast<uint64_t>(asset::max_amount) - amount_in, "reserve_in overflow");

        // Fee-on-input constant-product formula in __uint128_t:
        // amount_in_eff = amount_in * (10000 - fee_bps)
        // amount_out    = floor((amount_in_eff * reserve_out) / (reserve_in * 10000 + amount_in_eff))
        const __uint128_t amount_in_eff = static_cast<__uint128_t>(amount_in) * (BPS_DENOM - p.fee_bps);
        const __uint128_t numerator = amount_in_eff * static_cast<__uint128_t>(reserve_out);
        const __uint128_t denominator = static_cast<__uint128_t>(reserve_in) * BPS_DENOM + amount_in_eff;
        const __uint128_t out_128 = numerator / denominator; // floor: preserves k_after >= k_before

        check(out_128 > 0 && out_128 < reserve_out, "swap output out of bounds");
        const uint64_t amount_out = static_cast<uint64_t>(out_128);
        check(amount_out >= min_out, "slippage limit exceeded: output below min_out");

        // Explicit invariant verification: new_k >= old_k
        const __uint128_t old_k = static_cast<__uint128_t>(p.reserve_a) * p.reserve_b;
        const uint64_t next_a = is_a ? (p.reserve_a + amount_in) : (p.reserve_a - amount_out);
        const uint64_t next_b = is_a ? (p.reserve_b - amount_out) : (p.reserve_b + amount_in);
        const __uint128_t new_k = static_cast<__uint128_t>(next_a) * next_b;
        check(new_k >= old_k, "constant-product invariant violated");

        p.reserve_a = next_a;
        p.reserve_b = next_b;
        ps.set(p, get_self());

        const name out_contract = is_a ? p.token_b_contract : p.token_a_contract;
        const symbol out_symbol = is_a ? p.token_b_symbol : p.token_a_symbol;
        const asset payout{static_cast<int64_t>(amount_out), out_symbol};

        action(
            permission_level{get_self(), "active"_n},
            out_contract,
            "transfer"_n,
            std::make_tuple(get_self(), from, payout, std::string("amm swap output"))
        ).send();
    }

    // Mint LP shares from staged token A and token B deposits.
    [[eosio::action]]
    void addliq(const name& owner, uint64_t min_lp_out) {
        require_auth(owner);

        pool_singleton ps(get_self(), get_self().value);
        check(ps.exists(), "pool not initialized");
        auto p = ps.get();
        check(!p.paused, "pool is paused");

        deposits_table deps(get_self(), get_self().value);
        auto dit = deps.find(owner.value);
        check(dit != deps.end(), "no staged deposits");
        check(dit->amount_a > 0 && dit->amount_b > 0, "must stage both token A and token B");

        const uint64_t amt_a = dit->amount_a;
        const uint64_t amt_b = dit->amount_b;
        deps.erase(dit); // RAM hygiene

        uint64_t minted_lp = 0;
        if (p.total_lp == 0) {
            const uint64_t root = isqrt_128(static_cast<__uint128_t>(amt_a) * amt_b);
            check(root > MINIMUM_LIQUIDITY, "initial liquidity below MINIMUM_LIQUIDITY");
            minted_lp = root - MINIMUM_LIQUIDITY;
            p.total_lp = root; // MINIMUM_LIQUIDITY stays permanently locked
        } else {
            const __uint128_t lp_a = (static_cast<__uint128_t>(amt_a) * p.total_lp) / p.reserve_a;
            const __uint128_t lp_b = (static_cast<__uint128_t>(amt_b) * p.total_lp) / p.reserve_b;
            const __uint128_t chosen = lp_a < lp_b ? lp_a : lp_b;
            check(chosen > 0, "liquidity addition rounds to zero LP shares");
            check(chosen <= static_cast<__uint128_t>(asset::max_amount), "lp overflow");
            minted_lp = static_cast<uint64_t>(chosen);
            p.total_lp += minted_lp;
        }

        check(minted_lp >= min_lp_out, "minted LP shares below min_lp_out");
        check(p.reserve_a <= static_cast<uint64_t>(asset::max_amount) - amt_a, "reserve_a overflow");
        check(p.reserve_b <= static_cast<uint64_t>(asset::max_amount) - amt_b, "reserve_b overflow");
        p.reserve_a += amt_a;
        p.reserve_b += amt_b;
        ps.set(p, get_self());

        lp_table lps(get_self(), get_self().value);
        auto lit = lps.find(owner.value);
        if (lit == lps.end()) {
            lps.emplace(owner, [&](auto& r) {
                r.owner = owner;
                r.shares = minted_lp;
            });
        } else {
            lps.modify(lit, same_payer, [&](auto& r) {
                r.shares += minted_lp;
            });
        }
    }

    // Burn LP shares and withdraw proportional token A and token B (floor rounding favors the pool).
    [[eosio::action]]
    void removeliq(const name& owner, uint64_t lp_shares, uint64_t min_a_out, uint64_t min_b_out) {
        require_auth(owner);
        check(lp_shares > 0, "lp_shares must be positive");

        pool_singleton ps(get_self(), get_self().value);
        check(ps.exists(), "pool not initialized");
        auto p = ps.get();
        check(p.total_lp > lp_shares, "cannot drain locked minimum liquidity");

        lp_table lps(get_self(), get_self().value);
        auto lit = lps.find(owner.value);
        check(lit != lps.end() && lit->shares >= lp_shares, "insufficient LP shares");

        const uint64_t out_a = static_cast<uint64_t>(
            (static_cast<__uint128_t>(lp_shares) * p.reserve_a) / p.total_lp
        );
        const uint64_t out_b = static_cast<uint64_t>(
            (static_cast<__uint128_t>(lp_shares) * p.reserve_b) / p.total_lp
        );
        check(out_a >= min_a_out && out_b >= min_b_out, "withdrawal below minimum bounds");
        check(out_a > 0 && out_b > 0, "withdrawal rounds to zero");

        p.reserve_a -= out_a;
        p.reserve_b -= out_b;
        p.total_lp -= lp_shares;
        ps.set(p, get_self());

        if (lit->shares == lp_shares) {
            lps.erase(lit); // RAM hygiene
        } else {
            lps.modify(lit, same_payer, [&](auto& r) {
                r.shares -= lp_shares;
            });
        }

        action(
            permission_level{get_self(), "active"_n},
            p.token_a_contract,
            "transfer"_n,
            std::make_tuple(get_self(), owner, asset{static_cast<int64_t>(out_a), p.token_a_symbol}, std::string("amm remove liquidity A"))
        ).send();

        action(
            permission_level{get_self(), "active"_n},
            p.token_b_contract,
            "transfer"_n,
            std::make_tuple(get_self(), owner, asset{static_cast<int64_t>(out_b), p.token_b_symbol}, std::string("amm remove liquidity B"))
        ).send();
    }

private:
    static uint64_t parse_uint64(const std::string& s) {
        check(!s.empty() && s.size() <= 20, "invalid integer in memo");
        uint64_t val = 0;
        for (char c : s) {
            check(c >= '0' && c <= '9', "min_out must be decimal digits");
            const uint64_t digit = static_cast<uint64_t>(c - '0');
            check(val <= (UINT64_MAX - digit) / 10ULL, "min_out overflow");
            val = val * 10ULL + digit;
        }
        return val;
    }

    static uint64_t isqrt_128(__uint128_t n) {
        if (n == 0) return 0;
        __uint128_t x = n;
        __uint128_t y = (x + 1) >> 1;
        while (y < x) {
            x = y;
            y = (x + n / x) >> 1;
        }
        return static_cast<uint64_t>(x);
    }
};
