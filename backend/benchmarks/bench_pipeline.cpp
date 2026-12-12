#include "nanotick/feed_handler.hpp"
#include "nanotick/metrics.hpp"
#include "nanotick/order_book.hpp"
#include "nanotick/risk_engine.hpp"
#include "nanotick/spsc_ring_buffer.hpp"
#include "nanotick/strategy.hpp"
#include "nanotick/types.hpp"

#include <chrono>
#include <cstdint>
#include <iomanip>
#include <iostream>
#include <memory>
#include <thread>

int main() {
    using namespace nanotick;

    HighResTimerScope timer_scope;
    constexpr uint64_t kWarmup = 50'000;
    constexpr uint64_t kIterations = 500'000;

    TscCalibrator tsc;
    std::cout << "NanoTick Benchmark (TSC scale: " << std::fixed << std::setprecision(4)
              << tsc.ns_per_cycle() << " ns/cycle)\n\n";

    // -------------------------------------------------------------------------
    // 1. Single-Thread Hot-Path Tick-to-Trade Benchmark
    //    (std::bit_cast Parse -> OrderBook -> Avellaneda-Stoikov -> RiskEngine)
    // -------------------------------------------------------------------------
    {
        SyntheticExchange exchange(100.00, 12345);
        FeedParser parser;
        auto book = std::make_unique<OrderBook<65536, 16384>>();
        StrategyRunner<AvellanedaStoikovStrategy> strategy;
        RiskEngine risk;
        StrategyParams params{};
        params.max_orders_per_sec = 50'000'000; // Unthrottled for raw latency bench

        // Pre-seed book
        for (int64_t lvl = 1; lvl <= 12; ++lvl) {
            (void)book->add_limit_order(static_cast<uint64_t>(lvl * 2), Side::Bid, 10000 - lvl, 40);
            (void)book->add_limit_order(static_cast<uint64_t>(lvl * 2 + 1), Side::Ask, 10000 + lvl, 40);
        }

        // Pre-generate WirePackets to measure pure parser->book->strategy->risk path
        std::vector<WirePacket> packets(kWarmup + kIterations);
        for (auto& p : packets) {
            exchange.next_packet(p);
        }

        LatencyHistogram hist;
        MarketEvent ev{};
        uint64_t checksum = 0;

        const auto t_start = std::chrono::steady_clock::now();
        for (uint64_t i = 0; i < kWarmup + kIterations; ++i) {
            const uint64_t c0 = read_tsc();
            (void)parser.parse(packets[i], ev);

            switch (ev.event_type) {
                case EventType::Add:
                    (void)book->add_limit_order(ev.order_id, ev.side, ev.price_ticks, ev.quantity);
                    break;
                case EventType::Modify:
                    (void)book->modify_order(ev.order_id, ev.price_ticks, ev.quantity);
                    break;
                case EventType::Cancel:
                    (void)book->cancel_order(ev.order_id);
                    break;
                case EventType::Trade:
                    (void)book->add_market_order(ev.order_id, ev.side, ev.quantity);
                    break;
            }

            const MarketSnapshot snap{
                ev.seq_num,
                ev.ingress_tsc,
                book->best_bid_ticks(),
                book->best_ask_ticks(),
                book->mid_price_ticks(),
                book->top_imbalance(3)
            };
            const QuoteIntent intent = strategy.on_book_update(snap, 0, params);
            const QuoteRiskResult risk_res = risk.evaluate_quotes(intent, ev.exchange_ts_ns);
            const uint64_t c1 = read_tsc();

            checksum += static_cast<uint64_t>(risk_res.quotes.bid_price_ticks);
            if (i >= kWarmup) {
                hist.record_ns(tsc.cycles_to_ns(c1 > c0 ? (c1 - c0) : 1));
            }
        }
        const auto t_end = std::chrono::steady_clock::now();
        const double elapsed_s = std::chrono::duration<double>(t_end - t_start).count();
        const double throughput = static_cast<double>(kWarmup + kIterations) / elapsed_s;

        std::cout << "[Single-Thread Hot-Path Tick-to-Trade] (checksum=" << checksum << ")\n"
                  << "  Throughput : " << std::setprecision(0) << throughput << " msg/sec\n"
                  << "  p50        : " << hist.percentile_ns(0.50) << " ns\n"
                  << "  p99        : " << hist.percentile_ns(0.99) << " ns\n"
                  << "  p99.9      : " << hist.percentile_ns(0.999) << " ns\n"
                  << "  min / max  : " << hist.min_ns() << " ns / " << hist.max_ns() << " ns\n\n";
    }

    // -------------------------------------------------------------------------
    // 2. Multi-Thread Lock-Free SPSC Pipeline Throughput Benchmark
    // -------------------------------------------------------------------------
    {
        auto q_feed = std::make_unique<SPSCRingBuffer<MarketEvent, 8192>>();
        auto q_risk = std::make_unique<SPSCRingBuffer<QuoteIntent, 8192>>();
        auto book = std::make_unique<OrderBook<65536, 16384>>();

        for (int64_t lvl = 1; lvl <= 12; ++lvl) {
            (void)book->add_limit_order(static_cast<uint64_t>(lvl * 2), Side::Bid, 10000 - lvl, 40);
            (void)book->add_limit_order(static_cast<uint64_t>(lvl * 2 + 1), Side::Ask, 10000 + lvl, 40);
        }

        SyntheticExchange exchange(100.00, 99);
        std::vector<WirePacket> packets(kIterations);
        for (auto& p : packets) {
            exchange.next_packet(p);
        }

        LatencyHistogram pipe_hist;
        const auto t_start = std::chrono::steady_clock::now();

        std::thread feed_thr([&]() {
            FeedParser parser;
            MarketEvent ev{};
            for (uint64_t i = 0; i < kIterations; ++i) {
                (void)parser.parse(packets[i], ev);
                while (!q_feed->try_push(ev)) {
                    cpu_relax();
                }
            }
        });

        std::thread book_thr([&]() {
            StrategyRunner<AvellanedaStoikovStrategy> strategy;
            StrategyParams params{};
            params.max_orders_per_sec = 50'000'000;
            MarketEvent ev{};
            for (uint64_t i = 0; i < kIterations; ++i) {
                while (!q_feed->try_pop(ev)) {
                    cpu_relax();
                }
                if (ev.event_type == EventType::Add) {
                    (void)book->add_limit_order(ev.order_id, ev.side, ev.price_ticks, ev.quantity);
                } else if (ev.event_type == EventType::Modify) {
                    (void)book->modify_order(ev.order_id, ev.price_ticks, ev.quantity);
                } else if (ev.event_type == EventType::Cancel) {
                    (void)book->cancel_order(ev.order_id);
                } else {
                    (void)book->add_market_order(ev.order_id, ev.side, ev.quantity);
                }
                const MarketSnapshot snap{
                    ev.seq_num, ev.ingress_tsc,
                    book->best_bid_ticks(), book->best_ask_ticks(),
                    book->mid_price_ticks(), book->top_imbalance(3)
                };
                const QuoteIntent intent = strategy.on_book_update(snap, 0, params);
                while (!q_risk->try_push(intent)) {
                    cpu_relax();
                }
            }
        });

        std::thread risk_thr([&]() {
            RiskEngine risk;
            QuoteIntent intent{};
            for (uint64_t i = 0; i < kIterations; ++i) {
                while (!q_risk->try_pop(intent)) {
                    cpu_relax();
                }
                (void)risk.evaluate_quotes(intent, i + 1000000);
                const uint64_t egress_tsc = read_tsc();
                if (i >= kWarmup && egress_tsc >= intent.ingress_tsc) {
                    pipe_hist.record_ns(tsc.cycles_to_ns(egress_tsc - intent.ingress_tsc));
                }
            }
        });

        feed_thr.join();
        book_thr.join();
        risk_thr.join();

        const auto t_end = std::chrono::steady_clock::now();
        const double elapsed_s = std::chrono::duration<double>(t_end - t_start).count();
        const double throughput = static_cast<double>(kIterations) / elapsed_s;

        std::cout << "[3-Thread SPSC Pipeline - Saturated Throughput]\n"
                  << "  Throughput : " << std::setprecision(0) << throughput << " msg/sec\n"
                  << "  (Queueing backpressure latency omitted at full 8192-slot saturation)\n\n";
    }

    // -------------------------------------------------------------------------
    // 3. Multi-Thread Lock-Free SPSC Uncongested Wire-to-Order Latency
    //    (Paced below saturation at ~250k msg/sec to measure true inter-core transit)
    // -------------------------------------------------------------------------
    {
        constexpr uint64_t kLatencySamples = 100'000;
        constexpr uint64_t kLatencyWarmup  = 10'000;
        auto q_feed = std::make_unique<SPSCRingBuffer<MarketEvent, 8192>>();
        auto q_risk = std::make_unique<SPSCRingBuffer<QuoteIntent, 8192>>();
        auto book = std::make_unique<OrderBook<65536, 16384>>();

        for (int64_t lvl = 1; lvl <= 12; ++lvl) {
            (void)book->add_limit_order(static_cast<uint64_t>(lvl * 2), Side::Bid, 10000 - lvl, 40);
            (void)book->add_limit_order(static_cast<uint64_t>(lvl * 2 + 1), Side::Ask, 10000 + lvl, 40);
        }

        SyntheticExchange exchange(100.00, 321);
        std::vector<WirePacket> packets(kLatencySamples);
        for (auto& p : packets) {
            exchange.next_packet(p);
        }

        LatencyHistogram pipe_hist;

        std::thread risk_thr([&]() {
            RiskEngine risk;
            QuoteIntent intent{};
            for (uint64_t i = 0; i < kLatencySamples; ++i) {
                while (!q_risk->try_pop(intent)) {
                }
                (void)risk.evaluate_quotes(intent, i + 1000000);
                const uint64_t egress_tsc = read_tsc();
                if (i >= kLatencyWarmup && egress_tsc >= intent.ingress_tsc) {
                    pipe_hist.record_ns(tsc.cycles_to_ns(egress_tsc - intent.ingress_tsc));
                }
            }
        });

        std::thread book_thr([&]() {
            StrategyRunner<AvellanedaStoikovStrategy> strategy;
            StrategyParams params{};
            params.max_orders_per_sec = 50'000'000;
            MarketEvent ev{};
            for (uint64_t i = 0; i < kLatencySamples; ++i) {
                while (!q_feed->try_pop(ev)) {
                }
                if (ev.event_type == EventType::Add) {
                    (void)book->add_limit_order(ev.order_id, ev.side, ev.price_ticks, ev.quantity);
                } else if (ev.event_type == EventType::Modify) {
                    (void)book->modify_order(ev.order_id, ev.price_ticks, ev.quantity);
                } else if (ev.event_type == EventType::Cancel) {
                    (void)book->cancel_order(ev.order_id);
                } else {
                    (void)book->add_market_order(ev.order_id, ev.side, ev.quantity);
                }
                const MarketSnapshot snap{
                    ev.seq_num, ev.ingress_tsc,
                    book->best_bid_ticks(), book->best_ask_ticks(),
                    book->mid_price_ticks(), book->top_imbalance(3)
                };
                const QuoteIntent intent = strategy.on_book_update(snap, 0, params);
                while (!q_risk->try_push(intent)) {
                }
            }
        });

        std::thread feed_thr([&]() {
            FeedParser parser;
            MarketEvent ev{};
            const uint64_t pace_cycles = static_cast<uint64_t>(4000.0 / tsc.ns_per_cycle()); // ~250k msg/s
            for (uint64_t i = 0; i < kLatencySamples; ++i) {
                const uint64_t t0 = read_tsc();
                while (read_tsc() - t0 < pace_cycles) {
                }
                (void)parser.parse(packets[i], ev);
                while (!q_feed->try_push(ev)) {
                }
            }
        });

        feed_thr.join();
        book_thr.join();
        risk_thr.join();

        std::cout << "[3-Thread SPSC Pipeline - Wire-to-Order Transit (250k msg/s paced)]\n"
                  << "  p50        : " << pipe_hist.percentile_ns(0.50) << " ns\n"
                  << "  p99        : " << pipe_hist.percentile_ns(0.99) << " ns\n"
                  << "  p99.9      : " << pipe_hist.percentile_ns(0.999) << " ns\n"
                  << "  min / max  : " << pipe_hist.min_ns() << " ns / " << pipe_hist.max_ns() << " ns\n";
    }

    return 0;
}
