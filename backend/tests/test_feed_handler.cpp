#include "nanotick/feed_handler.hpp"

#include <gtest/gtest.h>
#include <cstddef>

namespace {

using nanotick::EventType;
using nanotick::FeedParser;
using nanotick::MarketEvent;
using nanotick::OrderType;
using nanotick::Side;
using nanotick::SyntheticExchange;
using nanotick::WirePacket;

TEST(FeedHandlerTest, ZeroCopyBitCastAndSequenceGapDetection) {
    FeedParser parser;
    MarketEvent ev{};

    const WirePacket p1 = SyntheticExchange::encode_event(
        1, 5001, EventType::Add, Side::Bid, OrderType::Limit, 10000, 25, 123456);
    ASSERT_TRUE(parser.parse(p1, ev));
    EXPECT_EQ(ev.seq_num, 1u);
    EXPECT_EQ(ev.order_id, 5001u);
    EXPECT_EQ(ev.price_ticks, 10000);
    EXPECT_EQ(ev.quantity, 25u);
    EXPECT_EQ(ev.event_type, EventType::Add);
    EXPECT_EQ(ev.side, Side::Bid);
    EXPECT_FALSE(ev.seq_gap_detected);

    // Next expected is 2, inject 5 -> gap detected
    const WirePacket p5 = SyntheticExchange::encode_event(
        5, 5002, EventType::Trade, Side::Ask, OrderType::Market, 9999, 10, 123999);
    ASSERT_TRUE(parser.parse(p5, ev));
    EXPECT_TRUE(ev.seq_gap_detected);
    EXPECT_EQ(parser.seq_gap_count(), 1u);

    // Next expected is 6 -> contiguous again
    const WirePacket p6 = SyntheticExchange::encode_event(
        6, 5001, EventType::Cancel, Side::Bid, OrderType::Limit, 10000, 25, 124500);
    ASSERT_TRUE(parser.parse(p6, ev));
    EXPECT_FALSE(ev.seq_gap_detected);
    EXPECT_EQ(parser.seq_gap_count(), 1u);
    EXPECT_EQ(parser.parsed_count(), 3u);
}

TEST(FeedHandlerTest, MalformedMagicRejected) {
    FeedParser parser;
    MarketEvent ev{};
    WirePacket bad{};
    bad.fill(std::byte{0xAA});
    EXPECT_FALSE(parser.parse(bad, ev));
    EXPECT_EQ(parser.malformed_count(), 1u);
}

TEST(FeedHandlerTest, SyntheticExchangeGbmAndShock) {
    SyntheticExchange ex(100.00, 777);
    FeedParser parser;
    WirePacket pkt{};
    MarketEvent ev{};

    for (int i = 0; i < 5000; ++i) {
        if (i == 2500) {
            ex.set_volatility_shock(true);
        }
        ex.next_packet(pkt);
        ASSERT_TRUE(parser.parse_bytes(std::span<const std::byte>(pkt), ev));
        EXPECT_FALSE(ev.seq_gap_detected);
        EXPECT_GT(ev.price_ticks, 0);
        EXPECT_GT(ev.quantity, 0u);
    }
    EXPECT_GT(ex.current_mid_price(), 10.0);
    EXPECT_EQ(parser.seq_gap_count(), 0u);

    // Trigger fault injection sequence gap
    ex.inject_sequence_gap(5);
    ex.next_packet(pkt);
    ASSERT_TRUE(parser.parse_bytes(std::span<const std::byte>(pkt), ev));
    EXPECT_TRUE(ev.seq_gap_detected);
    EXPECT_EQ(parser.seq_gap_count(), 1u);
}

} // namespace
