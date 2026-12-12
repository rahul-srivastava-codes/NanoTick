#pragma once

#include "nanotick/feed_handler.hpp"
#include "nanotick/logger.hpp"
#include "nanotick/metrics.hpp"
#include "nanotick/order_book.hpp"
#include "nanotick/risk_engine.hpp"
#include "nanotick/spsc_ring_buffer.hpp"
#include "nanotick/strategy.hpp"
#include "nanotick/types.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <memory>
#include <thread>

namespace nanotick {

/**
 * @brief End-to-End Lock-Free Market-Making & Tick-to-Trade Engine.
 *
 * Isolates 3 real-time hot-path threads connected exclusively via bounded,
 * cache-line-padded SPSC ring buffers:
 *   1. Feed Thread: SyntheticExchange -> packed WirePacket -> std::bit_cast FeedParser
 *   2. Book & Strategy Thread: Slab-allocated OrderBook + Avellaneda-Stoikov Strategy
 *   3. Risk & Order Gateway Thread: Nanosecond Pre-Trade Risk + rdtsc Latency Telemetry
 *
 * All hot-path threads emit structured diagnostic events through dedicated per-thread
 * lock-free SPSC log queues (zero mutexes, zero heap allocations on hot path).
 */
template <MarketMakingStrategyConcept StrategyT = AvellanedaStoikovStrategy>
class TradingEngine {
public:
    static constexpr std::size_t kFeedQueueCap      = 8192;
    static constexpr std::size_t kRiskQueueCap      = 4096;
    static constexpr std::size_t kMmAckQueueCap     = 1024;
    static constexpr std::size_t kTelemetryQueueCap = 64;
    static constexpr std::size_t kControlQueueCap   = 64;

    explicit TradingEngine(uint64_t target_rate_hz = 25000)
        : target_rate_hz_(target_rate_hz),
          book_(std::make_unique<OrderBook<65536, 16384>>()),
          q_feed_to_book_(std::make_unique<SPSCRingBuffer<MarketEvent, kFeedQueueCap>>()),
          q_book_to_risk_(std::make_unique<SPSCRingBuffer<QuoteIntent, kRiskQueueCap>>()),
          q_risk_to_book_(std::make_unique<SPSCRingBuffer<ApprovedQuotes, kMmAckQueueCap>>()),
          q_book_telemetry_(std::make_unique<SPSCRingBuffer<BookTelemetrySnapshot, kTelemetryQueueCap>>()),
          q_risk_telemetry_(std::make_unique<SPSCRingBuffer<RiskTelemetrySnapshot, kTelemetryQueueCap>>()),
          q_control_(std::make_unique<SPSCRingBuffer<ControlCommand, kControlQueueCap>>()),
          q_feed_log_(std::make_unique<HotPathLogger::QueueType>()),
          q_book_log_(std::make_unique<HotPathLogger::QueueType>()),
          q_risk_log_(std::make_unique<HotPathLogger::QueueType>()) {
        AsyncLogger::instance().register_hot_queue(q_feed_log_.get());
        AsyncLogger::instance().register_hot_queue(q_book_log_.get());
        AsyncLogger::instance().register_hot_queue(q_risk_log_.get());
        seed_initial_book();
    }

    ~TradingEngine() {
        stop();
        AsyncLogger::instance().unregister_hot_queue(q_feed_log_.get());
        AsyncLogger::instance().unregister_hot_queue(q_book_log_.get());
        AsyncLogger::instance().unregister_hot_queue(q_risk_log_.get());
    }

    TradingEngine(const TradingEngine&) = delete;
    TradingEngine& operator=(const TradingEngine&) = delete;

    void start() {
        if (running_.exchange(true, std::memory_order_acq_rel)) {
            return;
        }
        tsc_.calibrate();
        NT_LOG_COLD(LogLevel::Info, LogSection::Engine,
                    "Starting hot-path threads (target_rate=%llu msg/s, tsc=%.4f ns/cyc)",
                    static_cast<unsigned long long>(target_rate_hz_),
                    tsc_.ns_per_cycle());
        feed_thread_ = std::thread(&TradingEngine::run_feed_thread, this);
        book_thread_ = std::thread(&TradingEngine::run_book_strategy_thread, this);
        risk_thread_ = std::thread(&TradingEngine::run_risk_gateway_thread, this);
    }

    void stop() {
        if (!running_.exchange(false, std::memory_order_acq_rel)) {
            return;
        }
        NT_LOG_COLD(LogLevel::Info, LogSection::Engine, "Stopping hot-path threads...");
        if (feed_thread_.joinable()) feed_thread_.join();
        if (book_thread_.joinable()) book_thread_.join();
        if (risk_thread_.joinable()) risk_thread_.join();
        AsyncLogger::instance().drain_once();
        NT_LOG_COLD(LogLevel::Info, LogSection::Engine, "All hot-path threads stopped cleanly");
    }

    [[nodiscard]] bool is_running() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

    bool push_control_command(const ControlCommand& cmd) noexcept {
        if (cmd.has_feed_running) {
            feed_active_.store(cmd.feed_running, std::memory_order_release);
        }
        if (cmd.has_volatility_shock) {
            vol_shock_flag_.store(cmd.volatility_shock, std::memory_order_release);
        }
        if (cmd.inject_seq_gap) {
            seq_gap_inject_pending_.store(true, std::memory_order_release);
        }
        if (cmd.reset_stats) {
            reset_risk_stats_pending_.store(true, std::memory_order_release);
        }
        const bool ok = q_control_->try_push(cmd);
        if (!ok) {
            NT_LOG_COLD(LogLevel::Warn, LogSection::SpscQueue,
                        "Control queue full; dropped control update");
        }
        return ok;
    }

    bool poll_book_telemetry(BookTelemetrySnapshot& out) noexcept {
        bool got = false;
        while (q_book_telemetry_->try_pop(out)) {
            got = true;
        }
        return got;
    }

    bool poll_risk_telemetry(RiskTelemetrySnapshot& out) noexcept {
        bool got = false;
        while (q_risk_telemetry_->try_pop(out)) {
            got = true;
        }
        return got;
    }

    [[nodiscard]] double tsc_ns_per_cycle() const noexcept {
        return tsc_.ns_per_cycle();
    }

private:
    static void elevate_thread_priority() noexcept {
#ifdef _WIN32
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
#endif
    }

    void seed_initial_book() noexcept {
        const int64_t mid = price_to_ticks(100.00);
        uint64_t seed_oid = 1;
        for (int64_t lvl = 1; lvl <= 12; ++lvl) {
            const uint32_t bid_qty = static_cast<uint32_t>(35 + lvl * 8);
            const uint32_t ask_qty = static_cast<uint32_t>(35 + lvl * 8);
            (void)book_->add_limit_order(seed_oid++, Side::Bid, mid - lvl, bid_qty, false);
            (void)book_->add_limit_order(seed_oid++, Side::Ask, mid + lvl, ask_qty, false);
        }
    }

    void run_feed_thread() noexcept {
        elevate_thread_priority();
        HotPathLogger log(q_feed_log_.get());
        NT_LOG_HOT(log, LogLevel::Info, LogSection::FeedHandler,
                   "Feed thread online (target_rate=%llu msg/s)",
                   static_cast<unsigned long long>(target_rate_hz_));

        WirePacket packet{};
        MarketEvent ev{};

        const uint64_t interval_ns = (target_rate_hz_ > 0)
                                         ? (1'000'000'000ULL / target_rate_hz_)
                                         : 0ULL;
        uint64_t next_emit_ns = steady_now_ns();
        uint64_t backpressure_spins = 0;

        while (running_.load(std::memory_order_acquire)) {
            if (!feed_active_.load(std::memory_order_acquire)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
                next_emit_ns = steady_now_ns();
                continue;
            }

            if (seq_gap_inject_pending_.exchange(false, std::memory_order_acq_rel)) {
                exchange_.inject_sequence_gap(5);
            }
            exchange_.set_volatility_shock(vol_shock_flag_.load(std::memory_order_relaxed));
            exchange_.next_packet(packet);

            if (parser_.parse(packet, ev)) {
                if (ev.seq_gap_detected) {
                    NT_LOG_HOT(log, LogLevel::Warn, LogSection::FeedHandler,
                               "Sequence gap detected at seq=%llu (total_gaps=%llu)",
                               static_cast<unsigned long long>(ev.seq_num),
                               static_cast<unsigned long long>(parser_.seq_gap_count()));
                }

                uint32_t spin = 0;
                while (running_.load(std::memory_order_acquire) &&
                       !q_feed_to_book_->try_push(ev)) {
                    ++backpressure_spins;
                    if (backpressure_spins == 1 || (backpressure_spins % 100000ULL) == 0) {
                        NT_LOG_HOT(log, LogLevel::Warn, LogSection::SpscQueue,
                                   "q_feed_to_book backpressure (spins=%llu)",
                                   static_cast<unsigned long long>(backpressure_spins));
                    }
                    if (++spin < 64) {
                        cpu_relax();
                    } else {
                        std::this_thread::yield();
                    }
                }
            } else {
                NT_LOG_HOT(log, LogLevel::Error, LogSection::FeedHandler,
                           "Malformed wire packet magic rejected (total=%llu)",
                           static_cast<unsigned long long>(parser_.malformed_count()));
            }

            if (interval_ns > 0) {
                next_emit_ns += interval_ns;
                const uint64_t now = steady_now_ns();
                if (next_emit_ns > now) {
                    const uint64_t delta = next_emit_ns - now;
                    if (delta > 1'500'000ULL) {
                        std::this_thread::sleep_for(std::chrono::nanoseconds(delta - 1'000'000ULL));
                    }
                    while (steady_now_ns() < next_emit_ns &&
                           running_.load(std::memory_order_acquire)) {
                        cpu_relax();
                    }
                } else if (now - next_emit_ns > 5'000'000ULL) {
                    next_emit_ns = now;
                }
            }
        }
    }

    void run_book_strategy_thread() noexcept {
        elevate_thread_priority();
        HotPathLogger log(q_book_log_.get());
        NT_LOG_HOT(log, LogLevel::Info, LogSection::OrderBook,
                   "OrderBook & Strategy thread online (slab_cap=%zu)",
                   OrderBook<65536, 16384>::slab_capacity_orders());

        StrategyRunner<StrategyT> strategy{};
        StrategyParams params{};
        int64_t inventory = 0;
        double avg_entry_price = 0.0;
        double realized_pnl = 0.0;

        uint64_t messages_processed = 0;
        uint64_t seq_gaps = 0;
        uint64_t slab_exhaust_drops = 0;
        uint64_t risk_queue_drops = 0;
        uint64_t mm_bid_id = 0;
        uint64_t mm_ask_id = 0;
        uint64_t next_mm_order_id = 900'000'000ULL;
        int64_t last_reservation_ticks = price_to_ticks(100.00);

        std::array<AuditEntry, kMaxAuditEntries> fill_ring{};
        uint8_t fill_ring_count = 0;
        uint8_t fill_ring_head = 0;

        auto push_fill_audit = [&](const AuditEntry& entry) noexcept {
            fill_ring[fill_ring_head] = entry;
            fill_ring_head = static_cast<uint8_t>((fill_ring_head + 1) % kMaxAuditEntries);
            if (fill_ring_count < kMaxAuditEntries) {
                ++fill_ring_count;
            }
        };

        auto check_slab_status = [&](const typename OrderBook<65536, 16384>::MatchResult& res,
                                     uint64_t oid) noexcept {
            if (res.slab_exhausted) {
                ++slab_exhaust_drops;
                if (slab_exhaust_drops == 1 || (slab_exhaust_drops % 1000) == 0) {
                    NT_LOG_HOT(log, LogLevel::Error, LogSection::SlabPool,
                               "OrderBook slab/map exhausted at oid=%llu (drops=%llu)",
                               static_cast<unsigned long long>(oid),
                               static_cast<unsigned long long>(slab_exhaust_drops));
                }
            }
        };

        auto apply_mm_fill = [&](Side mm_side, int64_t fill_px_ticks, uint32_t qty, uint64_t oid) noexcept {
            const double px = ticks_to_price(fill_px_ticks);
            const int64_t signed_qty = (mm_side == Side::Bid)
                                           ? static_cast<int64_t>(qty)
                                           : -static_cast<int64_t>(qty);

            if (inventory == 0 || (inventory > 0 && signed_qty > 0) || (inventory < 0 && signed_qty < 0)) {
                const double old_notional = std::abs(static_cast<double>(inventory)) * avg_entry_price;
                const double add_notional = static_cast<double>(qty) * px;
                const int64_t new_inv = inventory + signed_qty;
                avg_entry_price = (old_notional + add_notional) /
                                  static_cast<double>(std::abs(new_inv));
                inventory = new_inv;
            } else {
                const int64_t abs_inv = std::abs(inventory);
                const int64_t close_qty = std::min<int64_t>(abs_inv, static_cast<int64_t>(qty));
                if (inventory > 0) {
                    realized_pnl += static_cast<double>(close_qty) * (px - avg_entry_price);
                } else {
                    realized_pnl += static_cast<double>(close_qty) * (avg_entry_price - px);
                }
                const int64_t new_inv = inventory + signed_qty;
                if ((inventory > 0 && new_inv < 0) || (inventory < 0 && new_inv > 0)) {
                    avg_entry_price = px;
                } else if (new_inv == 0) {
                    avg_entry_price = 0.0;
                }
                inventory = new_inv;
            }

            push_fill_audit(AuditEntry{
                steady_now_ns(),
                oid,
                fill_px_ticks,
                qty,
                mm_side,
                AuditKind::Fill,
                RejectReason::None
            });
        };

        auto process_match_fills = [&](const typename OrderBook<65536, 16384>::MatchResult& res,
                                       Side aggressor_side) noexcept {
            for (uint8_t i = 0; i < res.fill_count; ++i) {
                const FillRecord& f = res.fills[i];
                if (f.resting_is_mm) {
                    apply_mm_fill(f.resting_side, f.price_ticks, f.quantity, f.resting_order_id);
                    if (f.resting_order_id == mm_bid_id && book_->find_order(mm_bid_id) == nullptr) {
                        mm_bid_id = 0;
                    }
                    if (f.resting_order_id == mm_ask_id && book_->find_order(mm_ask_id) == nullptr) {
                        mm_ask_id = 0;
                    }
                }
                if (f.aggressor_is_mm) {
                    apply_mm_fill(aggressor_side, f.price_ticks, f.quantity, f.aggressor_order_id);
                }
            }
        };

        uint64_t last_telemetry_ns = steady_now_ns();
        MarketEvent ev{};
        ControlCommand cmd{};
        ApprovedQuotes ack{};
        uint32_t idle_spins = 0;

        while (running_.load(std::memory_order_acquire)) {
            bool did_work = false;

            while (q_control_->try_pop(cmd)) {
                if (cmd.has_gamma) params.gamma = std::clamp(cmd.gamma, 0.001, 2.0);
                if (cmd.has_kappa) params.kappa = std::clamp(cmd.kappa, 0.1, 10.0);
                if (cmd.has_base_spread) params.base_spread_ticks = std::clamp<int64_t>(cmd.base_spread_ticks, 2, 100);
                if (cmd.has_max_inventory) params.max_inventory = std::clamp<int64_t>(cmd.max_inventory, 10, 5000);
                if (cmd.has_max_order_size) params.max_order_size = std::clamp<uint32_t>(cmd.max_order_size, 1, 500);
                if (cmd.has_quote_size) params.quote_size = std::clamp<uint32_t>(cmd.quote_size, 1, 500);
                if (cmd.has_max_orders_per_sec) params.max_orders_per_sec = std::clamp<uint32_t>(cmd.max_orders_per_sec, 1, 1'000'000);
                if (cmd.has_volatility_shock) params.volatility_shock = cmd.volatility_shock;
                if (cmd.has_feed_running) params.feed_running = cmd.feed_running;
                if (cmd.reset_stats) {
                    if (mm_bid_id != 0) {
                        book_->cancel_order(mm_bid_id);
                        mm_bid_id = 0;
                    }
                    if (mm_ask_id != 0) {
                        book_->cancel_order(mm_ask_id);
                        mm_ask_id = 0;
                    }
                    inventory = 0;
                    avg_entry_price = 0.0;
                    realized_pnl = 0.0;
                    messages_processed = 0;
                    seq_gaps = 0;
                    fill_ring_count = 0;
                    fill_ring_head = 0;
                }

                NT_LOG_HOT(log, LogLevel::Info, LogSection::Strategy,
                           "Params updated: gamma=%.3f kappa=%.2f spread=%lld q_sz=%u max_ord=%u max_inv=%lld shock=%d feed=%d",
                           params.gamma,
                           params.kappa,
                           static_cast<long long>(params.base_spread_ticks),
                           params.quote_size,
                           params.max_order_size,
                           static_cast<long long>(params.max_inventory),
                           params.volatility_shock ? 1 : 0,
                           params.feed_running ? 1 : 0);
                did_work = true;
            }

            while (q_risk_to_book_->try_pop(ack)) {
                did_work = true;
                if (ack.bid_approved && ack.bid_size > 0) {
                    const OrderNode* existing = (mm_bid_id != 0) ? book_->find_order(mm_bid_id) : nullptr;
                    if (existing != nullptr) {
                        if (existing->price_ticks != ack.bid_price_ticks || existing->qty != ack.bid_size) {
                            auto r = book_->modify_order(mm_bid_id, ack.bid_price_ticks, ack.bid_size);
                            check_slab_status(r, mm_bid_id);
                            process_match_fills(r, Side::Bid);
                            if (book_->find_order(mm_bid_id) == nullptr) mm_bid_id = 0;
                        }
                    } else {
                        mm_bid_id = ++next_mm_order_id;
                        auto r = book_->add_limit_order(mm_bid_id, Side::Bid, ack.bid_price_ticks, ack.bid_size, true);
                        check_slab_status(r, mm_bid_id);
                        process_match_fills(r, Side::Bid);
                        if (book_->find_order(mm_bid_id) == nullptr) mm_bid_id = 0;
                    }
                } else if (mm_bid_id != 0) {
                    book_->cancel_order(mm_bid_id);
                    mm_bid_id = 0;
                }

                if (ack.ask_approved && ack.ask_size > 0) {
                    const OrderNode* existing = (mm_ask_id != 0) ? book_->find_order(mm_ask_id) : nullptr;
                    if (existing != nullptr) {
                        if (existing->price_ticks != ack.ask_price_ticks || existing->qty != ack.ask_size) {
                            auto r = book_->modify_order(mm_ask_id, ack.ask_price_ticks, ack.ask_size);
                            check_slab_status(r, mm_ask_id);
                            process_match_fills(r, Side::Ask);
                            if (book_->find_order(mm_ask_id) == nullptr) mm_ask_id = 0;
                        }
                    } else {
                        mm_ask_id = ++next_mm_order_id;
                        auto r = book_->add_limit_order(mm_ask_id, Side::Ask, ack.ask_price_ticks, ack.ask_size, true);
                        check_slab_status(r, mm_ask_id);
                        process_match_fills(r, Side::Ask);
                        if (book_->find_order(mm_ask_id) == nullptr) mm_ask_id = 0;
                    }
                } else if (mm_ask_id != 0) {
                    book_->cancel_order(mm_ask_id);
                    mm_ask_id = 0;
                }
            }

            int batch = 0;
            while (batch < 64 && q_feed_to_book_->try_pop(ev)) {
                did_work = true;
                ++batch;
                ++messages_processed;

                if (ev.seq_gap_detected) {
                    ++seq_gaps;
                    push_fill_audit(AuditEntry{
                        steady_now_ns(),
                        ev.seq_num,
                        ev.price_ticks,
                        ev.quantity,
                        ev.side,
                        AuditKind::SeqGap,
                        RejectReason::None
                    });
                }

                switch (ev.event_type) {
                    case EventType::Add: {
                        auto r = book_->add_limit_order(ev.order_id, ev.side, ev.price_ticks, ev.quantity, false);
                        check_slab_status(r, ev.order_id);
                        process_match_fills(r, ev.side);
                        break;
                    }
                    case EventType::Modify: {
                        auto r = book_->modify_order(ev.order_id, ev.price_ticks, ev.quantity);
                        check_slab_status(r, ev.order_id);
                        process_match_fills(r, ev.side);
                        break;
                    }
                    case EventType::Cancel: {
                        book_->cancel_order(ev.order_id);
                        break;
                    }
                    case EventType::Trade: {
                        auto r = book_->add_market_order(ev.order_id, ev.side, ev.quantity, false);
                        process_match_fills(r, ev.side);
                        break;
                    }
                }

                const MarketSnapshot snap{
                    ev.seq_num,
                    ev.ingress_tsc,
                    book_->best_bid_ticks(),
                    book_->best_ask_ticks(),
                    book_->mid_price_ticks(),
                    book_->top_imbalance(3)
                };

                if (snap.mid_price_ticks > 0) {
                    QuoteIntent intent = strategy.on_book_update(snap, inventory, params);
                    last_reservation_ticks = intent.reservation_price_ticks;
                    if (!q_book_to_risk_->try_push(intent)) {
                        ++risk_queue_drops;
                        if (risk_queue_drops == 1 || (risk_queue_drops % 10000) == 0) {
                            NT_LOG_HOT(log, LogLevel::Warn, LogSection::SpscQueue,
                                       "q_book_to_risk full; conflated quotes (drops=%llu)",
                                       static_cast<unsigned long long>(risk_queue_drops));
                        }
                    }
                }
            }

            const uint64_t now_ns = steady_now_ns();
            if (now_ns - last_telemetry_ns >= 33'000'000ULL) {
                last_telemetry_ns = now_ns;
                BookTelemetrySnapshot snap{};
                snap.timestamp_ns = now_ns;
                snap.messages_processed = messages_processed;
                snap.seq_gaps = seq_gaps;
                snap.best_bid_ticks = book_->best_bid_ticks();
                snap.best_ask_ticks = book_->best_ask_ticks();
                snap.mid_price_ticks = book_->mid_price_ticks();
                snap.reservation_price_ticks = last_reservation_ticks;
                snap.spread_ticks = book_->spread_ticks();

                if (const OrderNode* mb = (mm_bid_id ? book_->find_order(mm_bid_id) : nullptr)) {
                    snap.mm_bid_ticks = mb->price_ticks;
                    snap.mm_bid_size = mb->qty;
                }
                if (const OrderNode* ma = (mm_ask_id ? book_->find_order(mm_ask_id) : nullptr)) {
                    snap.mm_ask_ticks = ma->price_ticks;
                    snap.mm_ask_size = ma->qty;
                }

                snap.inventory = inventory;
                const double mid_px = ticks_to_price(snap.mid_price_ticks);
                double unrealized = 0.0;
                if (inventory > 0 && snap.mid_price_ticks > 0) {
                    unrealized = static_cast<double>(inventory) * (mid_px - avg_entry_price);
                } else if (inventory < 0 && snap.mid_price_ticks > 0) {
                    unrealized = static_cast<double>(-inventory) * (avg_entry_price - mid_px);
                }
                snap.realized_pnl = realized_pnl;
                snap.unrealized_pnl = unrealized;
                snap.total_pnl = realized_pnl + unrealized;
                snap.volatility = strategy.current_volatility();
                snap.imbalance = book_->top_imbalance(3);
                snap.active_orders = static_cast<uint32_t>(book_->active_order_count());
                snap.slab_used_orders = static_cast<uint32_t>(book_->slab_used_orders());
                snap.slab_cap_orders = static_cast<uint32_t>(OrderBook<65536, 16384>::slab_capacity_orders());
                snap.q_feed_to_book_pct = q_feed_to_book_->utilization_pct();
                snap.q_book_to_risk_pct = q_book_to_risk_->utilization_pct();
                snap.params = params;

                book_->snapshot_l2(snap.bids, snap.bid_level_count, snap.asks, snap.ask_level_count);

                snap.fill_count = fill_ring_count;
                for (uint8_t i = 0; i < fill_ring_count; ++i) {
                    const uint8_t idx = static_cast<uint8_t>(
                        (fill_ring_head + kMaxAuditEntries - 1 - i) % kMaxAuditEntries);
                    snap.recent_fills[i] = fill_ring[idx];
                }

                (void)q_book_telemetry_->try_push(snap);
            }

            if (did_work) {
                idle_spins = 0;
            } else {
                if (++idle_spins < 64) {
                    cpu_relax();
                } else {
                    std::this_thread::yield();
                }
            }
        }
    }

    void run_risk_gateway_thread() noexcept {
        elevate_thread_priority();
        HotPathLogger log(q_risk_log_.get());
        NT_LOG_HOT(log, LogLevel::Info, LogSection::RiskEngine,
                   "Risk & Order Gateway thread online");

        RiskEngine risk{};
        LatencyHistogram hist{};
        std::array<AuditEntry, kMaxAuditEntries> reject_ring{};
        uint8_t reject_ring_count = 0;
        uint8_t reject_ring_head = 0;

        auto push_reject_audit = [&](const AuditEntry& entry) noexcept {
            reject_ring[reject_ring_head] = entry;
            reject_ring_head = static_cast<uint8_t>((reject_ring_head + 1) % kMaxAuditEntries);
            if (reject_ring_count < kMaxAuditEntries) {
                ++reject_ring_count;
            }
        };

        uint64_t last_rate_ns = steady_now_ns();
        uint64_t last_telemetry_ns = last_rate_ns;
        uint64_t msgs_in_window = 0;
        uint64_t current_msg_per_sec = 0;
        uint64_t logged_rejects = 0;
        uint32_t idle_spins = 0;

        QuoteIntent intent{};
        while (running_.load(std::memory_order_acquire)) {
            if (reset_risk_stats_pending_.exchange(false, std::memory_order_acq_rel)) {
                hist.reset();
                risk.reset(steady_now_ns());
                reject_ring_count = 0;
                reject_ring_head = 0;
                logged_rejects = 0;
                NT_LOG_HOT(log, LogLevel::Info, LogSection::RiskEngine, "Session latency & risk stats reset");
            }
            bool did_work = false;
            while (q_book_to_risk_->try_pop(intent)) {
                did_work = true;
                ++msgs_in_window;

                const uint64_t now_ns = steady_now_ns();
                const QuoteRiskResult res = risk.evaluate_quotes(intent, now_ns);
                const uint64_t egress_tsc = read_tsc();

                if (egress_tsc >= intent.ingress_tsc && intent.ingress_tsc != 0) {
                    const uint64_t lat_ns = tsc_.cycles_to_ns(egress_tsc - intent.ingress_tsc);
                    hist.record_ns(lat_ns);
                }

                auto record_reject = [&](Side s, int64_t px, uint32_t qty, RejectReason reason) noexcept {
                    if (reason == RejectReason::None || reason == RejectReason::EnginePaused) return;
                    push_reject_audit(AuditEntry{
                        now_ns, intent.seq_num, px, qty, s, AuditKind::RiskReject, reason
                    });
                    ++logged_rejects;
                    if (logged_rejects <= 5 || (logged_rejects % 500) == 0) {
                        NT_LOG_HOT(log, LogLevel::Warn, LogSection::RiskEngine,
                                   "Pre-trade reject [%s] side=%s px=%.2f qty=%u (total=%llu)",
                                   reject_reason_str(reason),
                                   s == Side::Bid ? "BUY" : "SELL",
                                   ticks_to_price(px),
                                   qty,
                                   static_cast<unsigned long long>(risk.rejected_count()));
                    }
                };

                if (!res.quotes.bid_approved) {
                    record_reject(Side::Bid, intent.bid_price_ticks, intent.bid_size, res.bid_reject);
                }
                if (!res.quotes.ask_approved) {
                    record_reject(Side::Ask, intent.ask_price_ticks, intent.ask_size, res.ask_reject);
                }

                (void)q_risk_to_book_->try_push(res.quotes);
            }

            const uint64_t now_ns = steady_now_ns();
            if (now_ns - last_rate_ns >= 1'000'000'000ULL) {
                const double secs = static_cast<double>(now_ns - last_rate_ns) * 1e-9;
                current_msg_per_sec = static_cast<uint64_t>(static_cast<double>(msgs_in_window) / secs);
                msgs_in_window = 0;
                last_rate_ns = now_ns;
            }

            if (now_ns - last_telemetry_ns >= 33'000'000ULL) {
                last_telemetry_ns = now_ns;
                RiskTelemetrySnapshot rsnap{};
                rsnap.timestamp_ns = now_ns;
                rsnap.p50_ns = hist.percentile_ns(0.50);
                rsnap.p99_ns = hist.percentile_ns(0.99);
                rsnap.p999_ns = hist.percentile_ns(0.999);
                rsnap.min_ns = hist.min_ns();
                rsnap.max_ns = hist.max_ns();
                rsnap.msg_per_sec = current_msg_per_sec;
                rsnap.orders_accepted = risk.accepted_count();
                rsnap.orders_rejected = risk.rejected_count();
                rsnap.q_risk_to_book_pct = q_risk_to_book_->utilization_pct();

                rsnap.reject_count = reject_ring_count;
                for (uint8_t i = 0; i < reject_ring_count; ++i) {
                    const uint8_t idx = static_cast<uint8_t>(
                        (reject_ring_head + kMaxAuditEntries - 1 - i) % kMaxAuditEntries);
                    rsnap.recent_rejects[i] = reject_ring[idx];
                }

                (void)q_risk_telemetry_->try_push(rsnap);
            }

            if (did_work) {
                idle_spins = 0;
            } else {
                if (++idle_spins < 64) {
                    cpu_relax();
                } else {
                    std::this_thread::yield();
                }
            }
        }
    }

    uint64_t target_rate_hz_{25000};
    TscCalibrator tsc_{};
    SyntheticExchange exchange_{100.00, 42};
    FeedParser parser_{};

    std::unique_ptr<OrderBook<65536, 16384>> book_;
    std::unique_ptr<SPSCRingBuffer<MarketEvent, kFeedQueueCap>> q_feed_to_book_;
    std::unique_ptr<SPSCRingBuffer<QuoteIntent, kRiskQueueCap>> q_book_to_risk_;
    std::unique_ptr<SPSCRingBuffer<ApprovedQuotes, kMmAckQueueCap>> q_risk_to_book_;
    std::unique_ptr<SPSCRingBuffer<BookTelemetrySnapshot, kTelemetryQueueCap>> q_book_telemetry_;
    std::unique_ptr<SPSCRingBuffer<RiskTelemetrySnapshot, kTelemetryQueueCap>> q_risk_telemetry_;
    std::unique_ptr<SPSCRingBuffer<ControlCommand, kControlQueueCap>> q_control_;

    std::unique_ptr<HotPathLogger::QueueType> q_feed_log_;
    std::unique_ptr<HotPathLogger::QueueType> q_book_log_;
    std::unique_ptr<HotPathLogger::QueueType> q_risk_log_;

    std::atomic<bool> running_{false};
    std::atomic<bool> feed_active_{true};
    std::atomic<bool> vol_shock_flag_{false};
    std::atomic<bool> seq_gap_inject_pending_{false};
    std::atomic<bool> reset_risk_stats_pending_{false};

    std::thread feed_thread_;
    std::thread book_thread_;
    std::thread risk_thread_;
};

} // namespace nanotick
