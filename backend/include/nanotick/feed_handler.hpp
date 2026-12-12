#pragma once

#include "nanotick/metrics.hpp"
#include "nanotick/types.hpp"

#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <random>
#include <span>

namespace nanotick {

/**
 * @brief Synthetic Exchange simulator emitting packed binary L3 order flow
 *        with Geometric Brownian Motion (GBM) mid-price drift.
 *
 * Pre-allocates all active order tracking slots; zero heap allocations during
 * packet generation.
 */
class SyntheticExchange {
public:
    explicit SyntheticExchange(double initial_price = 100.00, uint64_t seed = 42) noexcept
        : mid_price_(initial_price),
          rng_(seed),
          uniform_(0.0, 1.0),
          normal_(0.0, 1.0) {}

    void set_volatility_shock(bool shock) noexcept {
        volatility_shock_ = shock;
    }

    [[nodiscard]] bool volatility_shock() const noexcept {
        return volatility_shock_;
    }

    [[nodiscard]] double current_mid_price() const noexcept {
        return mid_price_;
    }

    /**
     * @brief Injects a simulated packet drop by skipping seq_num forward.
     */
    void inject_sequence_gap(uint64_t skip = 5) noexcept {
        seq_num_ += skip;
    }

    /**
     * @brief Emits the next packed binary market event into out_packet.
     */
    void next_packet(WirePacket& out_packet) noexcept {
        // Advance GBM mid-price slightly each tick
        const double sigma = volatility_shock_ ? 0.0024 : 0.0005;
        constexpr double mu = 0.0;
        constexpr double dt = 0.01;
        const double z = normal_(rng_);
        const double drift = (mu - 0.5 * sigma * sigma) * dt;
        const double diff = sigma * std::sqrt(dt) * z;
        mid_price_ = std::clamp(mid_price_ * std::exp(drift + diff), 10.0, 10000.0);

        const int64_t mid_ticks = price_to_ticks(mid_price_);

        // Choose event type based on active order pool occupancy
        const double u = uniform_(rng_);
        WireMarketEvent wire{};
        wire.magic = kWireMagic;
        wire.seq_num = ++seq_num_;
        wire.exchange_ts_ns = steady_now_ns();
        wire.reserved = 0;

        if (active_count_ < 80 || u < 0.45) {
            // ADD limit order near mid-price
            const Side side = (uniform_(rng_) < 0.5) ? Side::Bid : Side::Ask;
            const int64_t offset = 1 + static_cast<int64_t>(std::floor(std::abs(normal_(rng_)) * 3.5));
            const int64_t px = (side == Side::Bid)
                                   ? std::max<int64_t>(1, mid_ticks - offset)
                                   : (mid_ticks + offset);
            const uint32_t qty = static_cast<uint32_t>(5 + (rng_() % 40));
            const uint64_t oid = ++next_order_id_;

            track_order(oid, side, px, qty);

            wire.order_id = oid;
            wire.price_ticks = px;
            wire.quantity = qty;
            wire.event_type = static_cast<uint8_t>(EventType::Add);
            wire.side = static_cast<uint8_t>(side);
            wire.order_type = static_cast<uint8_t>(OrderType::Limit);
        } else if (u < 0.70) {
            // CANCEL an existing synthetic order
            const std::size_t idx = rng_() % active_count_;
            const ActiveSyntheticOrder victim = active_orders_[idx];
            remove_tracked(idx);

            wire.order_id = victim.order_id;
            wire.price_ticks = victim.price_ticks;
            wire.quantity = victim.qty;
            wire.event_type = static_cast<uint8_t>(EventType::Cancel);
            wire.side = static_cast<uint8_t>(victim.side);
            wire.order_type = static_cast<uint8_t>(OrderType::Limit);
        } else if (u < 0.85) {
            // MODIFY an existing synthetic order (size or price update around mid)
            const std::size_t idx = rng_() % active_count_;
            ActiveSyntheticOrder& ord = active_orders_[idx];
            const int64_t offset = 1 + static_cast<int64_t>(rng_() % 8);
            const int64_t new_px = (ord.side == Side::Bid)
                                       ? std::max<int64_t>(1, mid_ticks - offset)
                                       : (mid_ticks + offset);
            const uint32_t new_qty = static_cast<uint32_t>(4 + (rng_() % 35));
            ord.price_ticks = new_px;
            ord.qty = new_qty;

            wire.order_id = ord.order_id;
            wire.price_ticks = new_px;
            wire.quantity = new_qty;
            wire.event_type = static_cast<uint8_t>(EventType::Modify);
            wire.side = static_cast<uint8_t>(ord.side);
            wire.order_type = static_cast<uint8_t>(OrderType::Limit);
        } else {
            // TRADE (aggressive market/crossing order sweeping top of book & MM quotes)
            const Side side = (uniform_(rng_) < 0.5) ? Side::Bid : Side::Ask;
            const uint32_t qty = static_cast<uint32_t>(3 + (rng_() % 22));
            const uint64_t oid = ++next_order_id_;

            wire.order_id = oid;
            wire.price_ticks = (side == Side::Bid) ? (mid_ticks + 5) : std::max<int64_t>(1, mid_ticks - 5);
            wire.quantity = qty;
            wire.event_type = static_cast<uint8_t>(EventType::Trade);
            wire.side = static_cast<uint8_t>(side);
            wire.order_type = static_cast<uint8_t>(OrderType::Market);
        }

        out_packet = std::bit_cast<WirePacket>(wire);
    }

    /**
     * @brief Helper to create an arbitrary packed binary WirePacket (useful for tests/injection).
     */
    [[nodiscard]] static WirePacket encode_event(uint64_t seq_num,
                                                 uint64_t order_id,
                                                 EventType type,
                                                 Side side,
                                                 OrderType order_type,
                                                 int64_t price_ticks,
                                                 uint32_t qty,
                                                 uint64_t exchange_ts_ns = 0) noexcept {
        WireMarketEvent wire{};
        wire.magic = kWireMagic;
        wire.seq_num = seq_num;
        wire.exchange_ts_ns = exchange_ts_ns ? exchange_ts_ns : steady_now_ns();
        wire.order_id = order_id;
        wire.price_ticks = price_ticks;
        wire.quantity = qty;
        wire.event_type = static_cast<uint8_t>(type);
        wire.side = static_cast<uint8_t>(side);
        wire.order_type = static_cast<uint8_t>(order_type);
        wire.reserved = 0;
        return std::bit_cast<WirePacket>(wire);
    }

private:
    struct ActiveSyntheticOrder {
        uint64_t order_id{0};
        int64_t  price_ticks{0};
        uint32_t qty{0};
        Side     side{Side::Bid};
    };

    static constexpr std::size_t kMaxTrackedOrders = 2048;

    void track_order(uint64_t oid, Side side, int64_t px, uint32_t qty) noexcept {
        if (active_count_ < kMaxTrackedOrders) {
            active_orders_[active_count_++] = ActiveSyntheticOrder{oid, px, qty, side};
        } else {
            // Overwrite oldest slot cyclically to stay bounded
            const std::size_t slot = oid % kMaxTrackedOrders;
            active_orders_[slot] = ActiveSyntheticOrder{oid, px, qty, side};
        }
    }

    void remove_tracked(std::size_t idx) noexcept {
        if (idx + 1 < active_count_) {
            active_orders_[idx] = active_orders_[active_count_ - 1];
        }
        --active_count_;
    }

    double mid_price_{100.00};
    uint64_t seq_num_{0};
    uint64_t next_order_id_{100000};
    bool volatility_shock_{false};

    std::mt19937_64 rng_;
    std::uniform_real_distribution<double> uniform_;
    std::normal_distribution<double> normal_;

    std::array<ActiveSyntheticOrder, kMaxTrackedOrders> active_orders_{};
    std::size_t active_count_{0};
};

/**
 * @brief Zero-copy binary feed parser with sequence gap detection.
 */
class FeedParser {
public:
    /**
     * @brief Decodes an arbitrary byte span without heap allocation.
     */
    [[nodiscard]] bool parse_bytes(std::span<const std::byte> raw, MarketEvent& out_event) noexcept {
        if (raw.size() < sizeof(WirePacket)) {
            ++malformed_count_;
            return false;
        }
        WirePacket pkt{};
        std::memcpy(pkt.data(), raw.data(), sizeof(WirePacket));
        return parse(pkt, out_event);
    }

    /**
     * @brief Decodes a WirePacket using std::bit_cast and detects sequence gaps.
     * @return true if magic header is valid and event is decoded.
     */
    [[nodiscard]] bool parse(const WirePacket& packet, MarketEvent& out_event) noexcept {
        const auto wire = std::bit_cast<WireMarketEvent>(packet);
        if (wire.magic != kWireMagic) {
            ++malformed_count_;
            return false;
        }

        bool gap = false;
        if (has_seen_seq_) {
            if (wire.seq_num != expected_seq_) {
                gap = true;
                ++seq_gap_count_;
            }
        } else {
            has_seen_seq_ = true;
        }
        expected_seq_ = wire.seq_num + 1;

        out_event.seq_num = wire.seq_num;
        out_event.exchange_ts_ns = wire.exchange_ts_ns;
        out_event.ingress_tsc = read_tsc();
        out_event.order_id = wire.order_id;
        out_event.price_ticks = wire.price_ticks;
        out_event.quantity = wire.quantity;
        out_event.event_type = static_cast<EventType>(wire.event_type);
        out_event.side = static_cast<Side>(wire.side);
        out_event.order_type = static_cast<OrderType>(wire.order_type);
        out_event.seq_gap_detected = gap;

        ++parsed_count_;
        return true;
    }

    void reset() noexcept {
        has_seen_seq_ = false;
        expected_seq_ = 1;
        seq_gap_count_ = 0;
        malformed_count_ = 0;
        parsed_count_ = 0;
    }

    [[nodiscard]] uint64_t seq_gap_count() const noexcept { return seq_gap_count_; }
    [[nodiscard]] uint64_t malformed_count() const noexcept { return malformed_count_; }
    [[nodiscard]] uint64_t parsed_count() const noexcept { return parsed_count_; }

private:
    bool     has_seen_seq_{false};
    uint64_t expected_seq_{1};
    uint64_t seq_gap_count_{0};
    uint64_t malformed_count_{0};
    uint64_t parsed_count_{0};
};

} // namespace nanotick
