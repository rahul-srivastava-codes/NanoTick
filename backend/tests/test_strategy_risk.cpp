#include "nanotick/logger.hpp"
#include "nanotick/metrics.hpp"
#include "nanotick/risk_engine.hpp"
#include "nanotick/strategy.hpp"
#include "nanotick/telemetry_server.hpp"

#include <gtest/gtest.h>
#include <filesystem>

namespace {

using nanotick::AvellanedaStoikovStrategy;
using nanotick::LatencyHistogram;
using nanotick::MarketSnapshot;
using nanotick::QuoteIntent;
using nanotick::RejectReason;
using nanotick::RiskEngine;
using nanotick::Side;
using nanotick::StrategyParams;
using nanotick::StrategyRunner;

TEST(StrategyTest, AvellanedaStoikovInventorySkewAndShock) {
    StrategyRunner<AvellanedaStoikovStrategy> runner;
    StrategyParams params{};
    params.gamma = 0.2;
    params.base_spread_ticks = 4;
    params.max_inventory = 100;
    params.quote_size = 20;

    const MarketSnapshot snap{1, 100, 9998, 10002, 10000, 0.0};

    const QuoteIntent flat = runner.on_book_update(snap, 0, params);
    const QuoteIntent long_q = runner.on_book_update(snap, 60, params);
    const QuoteIntent short_q = runner.on_book_update(snap, -60, params);

    EXPECT_LT(flat.bid_price_ticks, flat.ask_price_ticks);
    // Long inventory pushes reservation price lower to offload inventory
    EXPECT_LT(long_q.reservation_price_ticks, flat.reservation_price_ticks);
    // Short inventory pushes reservation price higher to attract bids
    EXPECT_GT(short_q.reservation_price_ticks, flat.reservation_price_ticks);

    // Volatility shock widens quoted spread
    params.volatility_shock = true;
    const QuoteIntent shocked = runner.on_book_update(snap, 0, params);
    EXPECT_GT(shocked.ask_price_ticks - shocked.bid_price_ticks,
              flat.ask_price_ticks - flat.bid_price_ticks);
}

TEST(RiskEngineTest, PreTradeLimitsAndRateThrottle) {
    RiskEngine risk;
    StrategyParams params{};
    params.max_inventory = 100;
    params.max_order_size = 25;
    params.max_orders_per_sec = 3;
    params.feed_running = true;

    const uint64_t t0 = 1'000'000'000ULL;

    // Order size violation
    auto r1 = risk.check_order(Side::Bid, 10000, 30, 0, params, t0);
    EXPECT_FALSE(r1.approved);
    EXPECT_EQ(r1.reason, RejectReason::MaxOrderSizeExceeded);

    // Max position violation (+90 + 20 = 110 > 100)
    auto r2 = risk.check_order(Side::Bid, 10000, 20, 90, params, t0);
    EXPECT_FALSE(r2.approved);
    EXPECT_EQ(r2.reason, RejectReason::MaxPositionExceeded);

    // Rate limit: 3 allowed in same ns, 4th rejected
    EXPECT_TRUE(risk.check_order(Side::Bid, 10000, 10, 0, params, t0).approved);
    EXPECT_TRUE(risk.check_order(Side::Ask, 10002, 10, 0, params, t0 + 100).approved);
    EXPECT_TRUE(risk.check_order(Side::Bid, 10000, 10, 0, params, t0 + 200).approved);

    auto r4 = risk.check_order(Side::Ask, 10002, 10, 0, params, t0 + 300);
    EXPECT_FALSE(r4.approved);
    EXPECT_EQ(r4.reason, RejectReason::RateLimitExceeded);

    // 1 second later tokens refill
    EXPECT_TRUE(risk.check_order(Side::Ask, 10002, 10, 0, params, t0 + 1'000'000'500ULL).approved);

    // Paused engine check
    params.feed_running = false;
    auto r_paused = risk.check_order(Side::Bid, 10000, 10, 0, params, t0 + 2'000'000'000ULL);
    EXPECT_FALSE(r_paused.approved);
    EXPECT_EQ(r_paused.reason, RejectReason::EnginePaused);
}

TEST(MetricsAndJsonTest, LatencyHistogramAndControlParsing) {
    LatencyHistogram hist;
    for (uint64_t i = 1; i <= 1000; ++i) {
        hist.record_ns(i <= 985 ? 180 : 1400);
    }
    EXPECT_LE(hist.percentile_ns(0.50), 200u);
    EXPECT_GE(hist.percentile_ns(0.99), 1400u);
    EXPECT_GE(hist.percentile_ns(0.999), 1400u);

    const auto cmd = nanotick::TelemetryServer::parse_control_json(
        R"({"gamma":0.15,"kappa":2.4,"base_spread_ticks":6,"max_inventory":350,"max_order_size":40,"quote_size":20,"volatility_shock":true,"feed_running":false,"inject_seq_gap":true,"reset_stats":true})");
    EXPECT_TRUE(cmd.has_gamma);
    EXPECT_DOUBLE_EQ(cmd.gamma, 0.15);
    EXPECT_TRUE(cmd.has_kappa);
    EXPECT_DOUBLE_EQ(cmd.kappa, 2.4);
    EXPECT_TRUE(cmd.has_base_spread);
    EXPECT_EQ(cmd.base_spread_ticks, 6);
    EXPECT_TRUE(cmd.has_max_inventory);
    EXPECT_EQ(cmd.max_inventory, 350);
    EXPECT_TRUE(cmd.has_max_order_size);
    EXPECT_EQ(cmd.max_order_size, 40u);
    EXPECT_TRUE(cmd.has_quote_size);
    EXPECT_EQ(cmd.quote_size, 20u);
    EXPECT_TRUE(cmd.has_volatility_shock);
    EXPECT_TRUE(cmd.volatility_shock);
    EXPECT_TRUE(cmd.has_feed_running);
    EXPECT_FALSE(cmd.feed_running);
    EXPECT_TRUE(cmd.inject_seq_gap);
    EXPECT_TRUE(cmd.reset_stats);
}

TEST(LoggerTest, LockFreeHotPathDrainsWithSectionAndLine) {
    const auto temp_log = std::filesystem::temp_directory_path() / "nanotick_test_logger.log";
    std::error_code ec;
    std::filesystem::remove(temp_log, ec);

    auto& logger = nanotick::AsyncLogger::instance();
    logger.configure(temp_log.string(), nanotick::LogLevel::Info);

    nanotick::HotPathLogger::QueueType q;
    logger.register_hot_queue(&q);
    nanotick::HotPathLogger hot(&q);

    NT_LOG_HOT(hot, nanotick::LogLevel::Error, nanotick::LogSection::OrderBook,
               "Test slab failure at oid=%d", 42);
    logger.drain_once();
    logger.unregister_hot_queue(&q);

    const auto logs = logger.recent_logs();
    ASSERT_FALSE(logs.empty());
    EXPECT_EQ(logs[0].level, nanotick::LogLevel::Error);
    EXPECT_EQ(logs[0].section, nanotick::LogSection::OrderBook);
    EXPECT_NE(std::string(logs[0].message).find("oid=42"), std::string::npos);

    const std::string json = nanotick::TelemetryServer::serialize_logs_json();
    EXPECT_NE(json.find("ORDER_BOOK"), std::string::npos);
    EXPECT_NE(json.find("oid=42"), std::string::npos);
    std::filesystem::remove(temp_log, ec);
}

} // namespace
