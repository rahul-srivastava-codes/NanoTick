#pragma once

#include "nanotick/types.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace nanotick {

struct RiskCheckResult {
    bool         approved{false};
    RejectReason reason{RejectReason::None};
};

struct QuoteRiskResult {
    ApprovedQuotes quotes{};
    RejectReason   bid_reject{RejectReason::None};
    RejectReason   ask_reject{RejectReason::None};
};

/**
 * @brief Nanosecond pre-trade risk engine enforcing:
 *   1. Feed/engine active check
 *   2. Price & quantity sanity
 *   3. Maximum single-order size
 *   4. Maximum net inventory position limit (per-side projection)
 *   5. O(1) nanosecond token-bucket orders-per-second rate limiter
 *
 * Zero heap allocations, zero mutexes.
 */
class RiskEngine {
public:
    RiskEngine() noexcept = default;

    void reset(uint64_t now_ns = 0) noexcept {
        tokens_ = 0.0;
        last_refill_ns_ = now_ns;
        initialized_ = false;
        accepted_count_ = 0;
        rejected_count_ = 0;
    }

    [[nodiscard]] RiskCheckResult check_order(Side side,
                                              int64_t price_ticks,
                                              uint32_t qty,
                                              int64_t current_inventory,
                                              const StrategyParams& params,
                                              uint64_t now_ns) noexcept {
        if (!params.feed_running) {
            ++rejected_count_;
            return {false, RejectReason::EnginePaused};
        }
        if (price_ticks <= 0 || qty == 0) {
            ++rejected_count_;
            return {false, RejectReason::InvalidPriceOrQty};
        }
        if (qty > params.max_order_size) {
            ++rejected_count_;
            return {false, RejectReason::MaxOrderSizeExceeded};
        }

        const int64_t signed_qty = (side == Side::Bid)
                                       ? static_cast<int64_t>(qty)
                                       : -static_cast<int64_t>(qty);
        const int64_t projected_inv = current_inventory + signed_qty;
        if (std::abs(projected_inv) > params.max_inventory) {
            ++rejected_count_;
            return {false, RejectReason::MaxPositionExceeded};
        }

        if (!consume_rate_token(params.max_orders_per_sec, now_ns)) {
            ++rejected_count_;
            return {false, RejectReason::RateLimitExceeded};
        }

        ++accepted_count_;
        return {true, RejectReason::None};
    }

    [[nodiscard]] QuoteRiskResult evaluate_quotes(const QuoteIntent& intent,
                                                  uint64_t now_ns) noexcept {
        QuoteRiskResult out{};
        out.quotes.seq_num = intent.seq_num;
        out.quotes.bid_price_ticks = intent.bid_price_ticks;
        out.quotes.ask_price_ticks = intent.ask_price_ticks;
        out.quotes.bid_size = intent.bid_size;
        out.quotes.ask_size = intent.ask_size;

        const RiskCheckResult bid_res = check_order(
            Side::Bid,
            intent.bid_price_ticks,
            intent.bid_size,
            intent.inventory,
            intent.params,
            now_ns);
        out.quotes.bid_approved = bid_res.approved;
        out.bid_reject = bid_res.reason;

        const RiskCheckResult ask_res = check_order(
            Side::Ask,
            intent.ask_price_ticks,
            intent.ask_size,
            intent.inventory,
            intent.params,
            now_ns);
        out.quotes.ask_approved = ask_res.approved;
        out.ask_reject = ask_res.reason;

        return out;
    }

    [[nodiscard]] uint64_t accepted_count() const noexcept { return accepted_count_; }
    [[nodiscard]] uint64_t rejected_count() const noexcept { return rejected_count_; }

private:
    bool consume_rate_token(uint32_t max_ops, uint64_t now_ns) noexcept {
        if (max_ops == 0) {
            return false;
        }
        const double cap = static_cast<double>(max_ops);
        if (!initialized_) {
            tokens_ = cap;
            last_refill_ns_ = now_ns;
            initialized_ = true;
        } else if (now_ns > last_refill_ns_) {
            const double elapsed_sec = static_cast<double>(now_ns - last_refill_ns_) * 1e-9;
            tokens_ = std::min(cap, tokens_ + elapsed_sec * cap);
            last_refill_ns_ = now_ns;
        }

        if (tokens_ < 1.0) {
            return false;
        }
        tokens_ -= 1.0;
        return true;
    }

    double   tokens_{0.0};
    uint64_t last_refill_ns_{0};
    bool     initialized_{false};
    uint64_t accepted_count_{0};
    uint64_t rejected_count_{0};
};

} // namespace nanotick
