#include "nanotick/order_book.hpp"

#include <gtest/gtest.h>
#include <cstdint>

namespace {

using Book = nanotick::OrderBook<1024, 256>;
using nanotick::Side;

TEST(SlabAllocatorTest, ExhaustionAndRecovery) {
    nanotick::SlabAllocator<uint64_t, 4> slab;
    EXPECT_EQ(slab.capacity(), 4u);
    EXPECT_EQ(slab.available(), 4u);

    uint64_t* a = slab.allocate(11);
    uint64_t* b = slab.allocate(22);
    uint64_t* c = slab.allocate(33);
    uint64_t* d = slab.allocate(44);
    EXPECT_NE(a, nullptr);
    EXPECT_NE(d, nullptr);
    EXPECT_EQ(slab.allocate(55), nullptr); // Exhausted
    EXPECT_EQ(slab.used_count(), 4u);

    slab.deallocate(b);
    EXPECT_EQ(slab.used_count(), 3u);
    uint64_t* e = slab.allocate(55);
    ASSERT_NE(e, nullptr);
    EXPECT_EQ(*e, 55u);

    slab.deallocate(a);
    slab.deallocate(c);
    slab.deallocate(d);
    slab.deallocate(e);
    EXPECT_EQ(slab.used_count(), 0u);
}

TEST(FlatHashMapTest, BackwardShiftDeletionStress) {
    nanotick::FlatHashMap<uint64_t, uint64_t, 1024> map;
    for (uint64_t round = 0; round < 20; ++round) {
        for (uint64_t i = 0; i < 400; ++i) {
            const uint64_t k = round * 1000 + i;
            ASSERT_TRUE(map.insert(k, k * 3 + 7));
        }
        for (uint64_t i = 0; i < 400; i += 2) {
            const uint64_t k = round * 1000 + i;
            ASSERT_TRUE(map.erase(k));
        }
        for (uint64_t i = 0; i < 400; ++i) {
            const uint64_t k = round * 1000 + i;
            auto* found = map.find(k);
            if (i % 2 == 0) {
                EXPECT_EQ(found, nullptr);
            } else {
                ASSERT_NE(found, nullptr);
                EXPECT_EQ(*found, k * 3 + 7);
            }
        }
        for (uint64_t i = 1; i < 400; i += 2) {
            const uint64_t k = round * 1000 + i;
            ASSERT_TRUE(map.erase(k));
        }
        EXPECT_EQ(map.size(), 0u);
    }
}

TEST(OrderBookTest, PriceTimePriorityAndPartialFills) {
    Book book;
    // Two resting asks at 10005 (FIFO: order 1 first, then order 2)
    auto r1 = book.add_limit_order(1, Side::Ask, 10005, 10, true);
    auto r2 = book.add_limit_order(2, Side::Ask, 10005, 20, false);
    auto r3 = book.add_limit_order(3, Side::Ask, 10008, 15, false);
    EXPECT_TRUE(r1.accepted && r2.accepted && r3.accepted);
    EXPECT_EQ(book.best_ask_ticks(), 10005);
    EXPECT_EQ(book.best_ask_volume(), 30u);

    // Incoming crossing bid for 18 @ 10006 -> should fully fill order 1 (10) and partial fill order 2 (8)
    auto m = book.add_limit_order(10, Side::Bid, 10006, 18, false);
    EXPECT_TRUE(m.accepted);
    EXPECT_EQ(m.executed_qty, 18u);
    EXPECT_EQ(m.remaining_qty, 0u);
    ASSERT_EQ(m.fill_count, 2u);

    EXPECT_EQ(m.fills[0].resting_order_id, 1u);
    EXPECT_EQ(m.fills[0].quantity, 10u);
    EXPECT_TRUE(m.fills[0].resting_is_mm);

    EXPECT_EQ(m.fills[1].resting_order_id, 2u);
    EXPECT_EQ(m.fills[1].quantity, 8u);
    EXPECT_FALSE(m.fills[1].resting_is_mm);

    EXPECT_EQ(book.find_order(1), nullptr);
    const auto* rem2 = book.find_order(2);
    ASSERT_NE(rem2, nullptr);
    EXPECT_EQ(rem2->qty, 12u);
    EXPECT_EQ(book.best_ask_volume(), 12u);
}

TEST(OrderBookTest, SpreadCrossingAndMarketSweep) {
    Book book;
    (void)book.add_limit_order(1, Side::Bid, 9998, 10);
    (void)book.add_limit_order(2, Side::Bid, 9995, 25);
    (void)book.add_limit_order(3, Side::Ask, 10002, 12);
    (void)book.add_limit_order(4, Side::Ask, 10005, 20);
    EXPECT_EQ(book.spread_ticks(), 4);

    // Aggressive ask crossing both bid levels and leaving 5 resting @ 9994
    auto cross = book.add_limit_order(5, Side::Ask, 9994, 40);
    EXPECT_EQ(cross.executed_qty, 35u);
    EXPECT_EQ(cross.remaining_qty, 5u);
    EXPECT_EQ(book.best_bid_ticks(), 0);
    EXPECT_EQ(book.best_ask_ticks(), 9994);

    // Market buy sweeping 15 -> fills 5 @ 9994 and 10 @ 10002
    auto mkt = book.add_market_order(6, Side::Bid, 15);
    EXPECT_EQ(mkt.executed_qty, 15u);
    EXPECT_EQ(mkt.remaining_qty, 0u);
    EXPECT_EQ(book.best_ask_ticks(), 10002);
    EXPECT_EQ(book.best_ask_volume(), 2u);
}

TEST(OrderBookTest, ModifyPriorityAndCancelReplaceRaces) {
    Book book;
    (void)book.add_limit_order(100, Side::Bid, 10000, 20);
    (void)book.add_limit_order(101, Side::Bid, 10000, 20);

    // In-place qty reduction preserves FIFO time priority (100 stays ahead of 101)
    auto mod_down = book.modify_order(100, 10000, 12);
    EXPECT_TRUE(mod_down.accepted);

    auto sweep = book.add_market_order(200, Side::Ask, 15);
    ASSERT_EQ(sweep.fill_count, 2u);
    EXPECT_EQ(sweep.fills[0].resting_order_id, 100u);
    EXPECT_EQ(sweep.fills[0].quantity, 12u);
    EXPECT_EQ(sweep.fills[1].resting_order_id, 101u);
    EXPECT_EQ(sweep.fills[1].quantity, 3u);

    // Cancel-replace race: order 100 was just filled by market sweep!
    // Late modify or cancel on 100 must safely fail without corruption.
    auto stale_mod = book.modify_order(100, 10001, 25);
    EXPECT_FALSE(stale_mod.accepted);
    EXPECT_FALSE(book.cancel_order(100));

    // Order 101 still has 17 left -> invalid price modify must NOT delete it
    auto bad_mod = book.modify_order(101, 0, 10);
    EXPECT_FALSE(bad_mod.accepted);
    ASSERT_NE(book.find_order(101), nullptr);
    EXPECT_EQ(book.find_order(101)->qty, 17u);

    // Valid cancel-replace to higher price works cleanly
    auto valid_mod = book.modify_order(101, 10001, 30);
    EXPECT_TRUE(valid_mod.accepted);
    EXPECT_EQ(book.best_bid_ticks(), 10001);
    EXPECT_EQ(book.best_bid_volume(), 30u);
}

TEST(OrderBookTest, SlabExhaustionFlaggedCleanly) {
    nanotick::OrderBook<16, 16> small_book;
    for (uint64_t i = 1; i <= 16; ++i) {
        auto r = small_book.add_limit_order(i, Side::Bid, 10000 - static_cast<int64_t>(i), 10);
        EXPECT_TRUE(r.accepted);
        EXPECT_FALSE(r.slab_exhausted);
    }
    auto overflow = small_book.add_limit_order(17, Side::Bid, 9900, 10);
    EXPECT_TRUE(overflow.slab_exhausted);
    EXPECT_EQ(small_book.active_order_count(), 16u);
}

} // namespace
