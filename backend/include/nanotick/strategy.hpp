#pragma once

#include "nanotick/types.hpp"

#include <algorithm>
#include <cmath>
#include <concepts>
#include <cstdint>

namespace nanotick {

struct MarketSnapshot {
    uint64_t seq_num{0};
    uint64_t ingress_tsc{0};
    int64_t  best_bid_ticks{0};
    int64_t  best_ask_ticks{0};
    int64_t  mid_price_ticks{0};
    double   imbalance{0.0};
};

/**
 * @brief C++20 Concept enforcing static polymorphism for market-making strategies
 *        with zero virtual function dispatch overhead on the hot path.
 */
template <typename S>
concept MarketMakingStrategyConcept = requires(
    S strategy,
    const MarketSnapshot& snapshot,
    int64_t inventory,
    const StrategyParams& params
) {
    { strategy.compute_quotes(snapshot, inventory, params) } -> std::same_as<QuoteIntent>;
    { strategy.current_volatility() } -> std::same_as<double>;
    { strategy.reset() } -> std::same_as<void>;
};

/**
 * @brief Avellaneda-Stoikov optimal market-making model with order-book imbalance tilt
 *        and EWMA realized volatility estimation.
 */
class AvellanedaStoikovStrategy {
public:
    AvellanedaStoikovStrategy() noexcept = default;

    void reset() noexcept {
        last_mid_ticks_ = 0;
        ewma_var_ = 1.2; // initial variance in tick^2 units
        sigma_ticks_ = std::sqrt(ewma_var_);
    }

    [[nodiscard]] QuoteIntent compute_quotes(const MarketSnapshot& snapshot,
                                             int64_t inventory,
                                             const StrategyParams& params) noexcept {
        QuoteIntent intent{};
        intent.ingress_tsc = snapshot.ingress_tsc;
        intent.seq_num = snapshot.seq_num;
        intent.mid_price_ticks = snapshot.mid_price_ticks;
        intent.inventory = inventory;
        intent.params = params;

        if (snapshot.mid_price_ticks <= 0) {
            return intent;
        }

        // Update EWMA variance in tick units
        if (last_mid_ticks_ > 0) {
            const double diff = static_cast<double>(snapshot.mid_price_ticks - last_mid_ticks_);
            constexpr double alpha = 0.04;
            ewma_var_ = (1.0 - alpha) * ewma_var_ + alpha * (diff * diff);
            ewma_var_ = std::clamp(ewma_var_, 0.25, 2500.0);
        }
        last_mid_ticks_ = snapshot.mid_price_ticks;

        const double shock_mult = params.volatility_shock ? 3.5 : 1.0;
        sigma_ticks_ = std::sqrt(ewma_var_) * shock_mult;
        const double sigma2 = sigma_ticks_ * sigma_ticks_;

        const double gamma = std::max(params.gamma, 1e-4);
        const double kappa = std::max(params.kappa, 0.1);
        const double tau = std::max(params.time_horizon, 0.05);

        // Reservation price: r = s - q * gamma * sigma^2 * tau + alpha_imb * I
        const double s = static_cast<double>(snapshot.mid_price_ticks);
        const double q = static_cast<double>(inventory);
        constexpr double kImbalanceAlphaTicks = 1.25;

        const double inv_skew = q * gamma * sigma2 * tau;
        const double imb_tilt = kImbalanceAlphaTicks * snapshot.imbalance;
        const double reservation = s - inv_skew + imb_tilt;

        // Optimal Avellaneda-Stoikov spread:
        // delta = gamma * sigma^2 * tau + (2 / gamma) * ln(1 + gamma / kappa)
        const double as_spread = gamma * sigma2 * tau + (2.0 / gamma) * std::log(1.0 + (gamma / kappa));
        const double min_spread = static_cast<double>(std::max<int64_t>(2, params.base_spread_ticks)) *
                                  (params.volatility_shock ? 2.0 : 1.0);
        const double total_spread = std::max(as_spread, min_spread);
        const double half_spread = total_spread * 0.5;

        int64_t bid_px = static_cast<int64_t>(std::floor(reservation - half_spread));
        int64_t ask_px = static_cast<int64_t>(std::ceil(reservation + half_spread));

        // Guard against crossed or invalid quotes
        bid_px = std::max<int64_t>(1, bid_px);
        if (ask_px <= bid_px) {
            ask_px = bid_px + std::max<int64_t>(2, params.base_spread_ticks);
        }

        // Taper order size smoothly as inventory approaches max_inventory
        const uint32_t base_qty = std::max<uint32_t>(1, params.quote_size);
        const int64_t max_inv = std::max<int64_t>(1, params.max_inventory);
        const double inv_ratio = static_cast<double>(inventory) / static_cast<double>(max_inv);

        const double bid_scale = std::clamp(1.0 - std::max(0.0, inv_ratio), 0.15, 1.0);
        const double ask_scale = std::clamp(1.0 + std::min(0.0, inv_ratio), 0.15, 1.0);

        intent.bid_price_ticks = bid_px;
        intent.ask_price_ticks = ask_px;
        intent.bid_size = std::max<uint32_t>(1, static_cast<uint32_t>(std::llround(base_qty * bid_scale)));
        intent.ask_size = std::max<uint32_t>(1, static_cast<uint32_t>(std::llround(base_qty * ask_scale)));
        intent.reservation_price_ticks = std::max<int64_t>(1, static_cast<int64_t>(std::llround(reservation)));
        intent.volatility = sigma_ticks_;
        return intent;
    }

    [[nodiscard]] double current_volatility() const noexcept {
        return sigma_ticks_;
    }

private:
    int64_t last_mid_ticks_{0};
    double  ewma_var_{1.2};
    double  sigma_ticks_{1.0954};
};

static_assert(MarketMakingStrategyConcept<AvellanedaStoikovStrategy>);

/**
 * @brief Pipeline wrapper parameterized via static polymorphism (no virtual dispatch).
 */
template <MarketMakingStrategyConcept StrategyT>
class StrategyRunner {
public:
    [[nodiscard]] QuoteIntent on_book_update(const MarketSnapshot& snapshot,
                                             int64_t inventory,
                                             const StrategyParams& params) noexcept {
        return strategy_.compute_quotes(snapshot, inventory, params);
    }

    void reset() noexcept { strategy_.reset(); }

    [[nodiscard]] double current_volatility() const noexcept {
        return strategy_.current_volatility();
    }

private:
    StrategyT strategy_{};
};

} // namespace nanotick
