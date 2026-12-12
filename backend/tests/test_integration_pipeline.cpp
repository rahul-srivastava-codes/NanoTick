#include "nanotick/engine.hpp"
#include "nanotick/logger.hpp"
#include "nanotick/telemetry_server.hpp"

#include <gtest/gtest.h>
#include <chrono>
#include <filesystem>
#include <thread>

namespace {

using namespace nanotick;

TEST(IntegrationPipelineTest, MultiThreadedEngineProducesBookLatencyAndAppliesControls) {
    const auto log_path = std::filesystem::temp_directory_path() / "nanotick_int_pipeline.log";
    std::error_code ec;
    std::filesystem::remove(log_path, ec);

    auto& logger = AsyncLogger::instance();
    logger.configure(log_path.string(), LogLevel::Info);
    logger.start();

    TradingEngine<AvellanedaStoikovStrategy> engine(40000);
    engine.start();

    BookTelemetrySnapshot book_snap{};
    RiskTelemetrySnapshot risk_snap{};
    bool got_book = false;
    bool got_risk = false;

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline && (!got_book || !got_risk || book_snap.messages_processed < 500)) {
        if (engine.poll_book_telemetry(book_snap)) got_book = true;
        if (engine.poll_risk_telemetry(risk_snap)) got_risk = true;
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }

    ASSERT_TRUE(got_book);
    ASSERT_TRUE(got_risk);
    EXPECT_GT(book_snap.messages_processed, 500u);
    EXPECT_GT(book_snap.bid_level_count, 0u);
    EXPECT_GT(book_snap.ask_level_count, 0u);
    EXPECT_LT(book_snap.best_bid_ticks, book_snap.best_ask_ticks);
    EXPECT_GT(risk_snap.orders_accepted, 0u);
    EXPECT_GT(risk_snap.p50_ns, 0u);
    EXPECT_LE(book_snap.slab_used_orders, book_snap.slab_cap_orders);

    // Push live parameter update + sequence gap fault injection
    ControlCommand cmd{};
    cmd.has_gamma = true;
    cmd.gamma = 0.21;
    cmd.has_kappa = true;
    cmd.kappa = 2.8;
    cmd.has_volatility_shock = true;
    cmd.volatility_shock = true;
    cmd.inject_seq_gap = true;
    ASSERT_TRUE(engine.push_control_command(cmd));

    bool observed_update = false;
    const auto ctrl_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < ctrl_deadline) {
        if (engine.poll_book_telemetry(book_snap)) {
            if (book_snap.params.volatility_shock && book_snap.seq_gaps >= 1 &&
                std::abs(book_snap.params.gamma - 0.21) < 1e-6) {
                observed_update = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(observed_update);
    EXPECT_DOUBLE_EQ(book_snap.params.kappa, 2.8);

    // Reset session stats cleanly
    ControlCommand reset_cmd{};
    reset_cmd.reset_stats = true;
    ASSERT_TRUE(engine.push_control_command(reset_cmd));

    bool observed_reset = false;
    const auto reset_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < reset_deadline) {
        if (engine.poll_book_telemetry(book_snap)) {
            if (book_snap.seq_gaps == 0 && book_snap.inventory == 0) {
                observed_reset = true;
                break;
            }
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(observed_reset);

    engine.stop();
    logger.stop();
    std::filesystem::remove(log_path, ec);
}

TEST(IntegrationPipelineTest, RiskRejectionStormAndRecoveryOnLiveEngine) {
    TradingEngine<AvellanedaStoikovStrategy> engine(30000);
    engine.start();

    // Force quote_size (30) > max_order_size (10) -> triggers pre-trade rejections
    ControlCommand storm_cmd{};
    storm_cmd.has_quote_size = true;
    storm_cmd.quote_size = 30;
    storm_cmd.has_max_order_size = true;
    storm_cmd.max_order_size = 10;
    ASSERT_TRUE(engine.push_control_command(storm_cmd));

    RiskTelemetrySnapshot risk_snap{};
    bool saw_rejects = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < deadline) {
        if (engine.poll_risk_telemetry(risk_snap) && risk_snap.orders_rejected > 0 && risk_snap.reject_count > 0) {
            saw_rejects = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    ASSERT_TRUE(saw_rejects);
    EXPECT_EQ(risk_snap.recent_rejects[0].reject_reason, RejectReason::MaxOrderSizeExceeded);

    // Recover limits and verify orders get accepted again
    ControlCommand recover_cmd{};
    recover_cmd.has_max_order_size = true;
    recover_cmd.max_order_size = 50;
    recover_cmd.has_quote_size = true;
    recover_cmd.quote_size = 12;
    ASSERT_TRUE(engine.push_control_command(recover_cmd));

    const uint64_t prev_accepted = risk_snap.orders_accepted;
    bool recovered = false;
    const auto rec_deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
    while (std::chrono::steady_clock::now() < rec_deadline) {
        if (engine.poll_risk_telemetry(risk_snap) && risk_snap.orders_accepted > prev_accepted) {
            recovered = true;
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
    EXPECT_TRUE(recovered);
    engine.stop();
}

TEST(IntegrationPipelineTest, ClosedLoopStrategyBookRiskFillAccounting) {
    OrderBook<1024, 256> book;
    StrategyRunner<AvellanedaStoikovStrategy> strategy;
    RiskEngine risk;

    // Seed book around $100.00 (10000 ticks)
    (void)book.add_limit_order(1, Side::Bid, 9997, 50);
    (void)book.add_limit_order(2, Side::Ask, 10003, 50);

    StrategyParams params{};
    params.gamma = 0.05;
    params.base_spread_ticks = 4;
    params.quote_size = 10;
    params.max_order_size = 50;
    params.max_inventory = 100;

    const MarketSnapshot snap{
        1, 100, book.best_bid_ticks(), book.best_ask_ticks(), book.mid_price_ticks(), 0.0
    };
    const QuoteIntent intent = strategy.on_book_update(snap, 0, params);
    const QuoteRiskResult qres = risk.evaluate_quotes(intent, 1'000'000ULL);
    ASSERT_TRUE(qres.quotes.bid_approved);
    ASSERT_TRUE(qres.quotes.ask_approved);

    // Place MM quotes
    auto b_res = book.add_limit_order(9001, Side::Bid, qres.quotes.bid_price_ticks, qres.quotes.bid_size, true);
    auto a_res = book.add_limit_order(9002, Side::Ask, qres.quotes.ask_price_ticks, qres.quotes.ask_size, true);
    ASSERT_TRUE(b_res.accepted && a_res.accepted);

    // Aggressor sells into our MM bid, then buys our MM ask -> captures spread!
    auto fill_bid = book.add_market_order(5001, Side::Ask, qres.quotes.bid_size, false);
    auto fill_ask = book.add_market_order(5002, Side::Bid, qres.quotes.ask_size, false);
    ASSERT_EQ(fill_bid.fill_count, 1u);
    ASSERT_EQ(fill_ask.fill_count, 1u);
    EXPECT_TRUE(fill_bid.fills[0].resting_is_mm);
    EXPECT_TRUE(fill_ask.fills[0].resting_is_mm);
    EXPECT_GT(fill_ask.fills[0].price_ticks, fill_bid.fills[0].price_ticks);
}

TEST(IntegrationPipelineTest, TelemetryServerPortConflictDetectedCleanly) {
    EngineBridge bridge{};
    TelemetryServer server_a(19101, bridge);
    ASSERT_TRUE(server_a.start());

    TelemetryServer server_b(19101, bridge);
    EXPECT_FALSE(server_b.start());
    EXPECT_FALSE(server_b.is_running());

    server_a.stop();
}

} // namespace
