#include "nanotick/spsc_ring_buffer.hpp"

#include <gtest/gtest.h>
#include <cstdint>
#include <thread>
#include <vector>

namespace {

TEST(SPSCRingBufferTest, BasicPushPopAndFullEmpty) {
    nanotick::SPSCRingBuffer<int, 4> q;
    EXPECT_TRUE(q.empty_approx());
    EXPECT_EQ(q.capacity(), 4u);

    EXPECT_TRUE(q.try_push(10));
    EXPECT_TRUE(q.try_push(20));
    EXPECT_TRUE(q.try_push(30));
    EXPECT_TRUE(q.try_push(40));
    EXPECT_FALSE(q.try_push(50)); // Full

    EXPECT_EQ(q.size_approx(), 4u);
    EXPECT_DOUBLE_EQ(q.utilization_pct(), 100.0);

    int val = 0;
    EXPECT_TRUE(q.try_pop(val));
    EXPECT_EQ(val, 10);
    EXPECT_TRUE(q.try_pop(val));
    EXPECT_EQ(val, 20);
    EXPECT_TRUE(q.try_push(50));
    EXPECT_TRUE(q.try_push(60));
    EXPECT_FALSE(q.try_push(70));

    std::vector<int> out;
    while (q.try_pop(val)) {
        out.push_back(val);
    }
    EXPECT_EQ(out, (std::vector<int>{30, 40, 50, 60}));
    EXPECT_TRUE(q.empty_approx());
}

TEST(SPSCRingBufferTest, MultiThreadedStressTest) {
    constexpr uint64_t kCount = 2'000'000ULL;
    struct Payload {
        uint64_t seq;
        uint64_t checksum;
    };

    auto q = std::make_unique<nanotick::SPSCRingBuffer<Payload, 4096>>();

    std::thread producer([&]() {
        for (uint64_t i = 1; i <= kCount; ++i) {
            Payload p{i, i * 2654435761ULL};
            while (!q->try_push(p)) {
                std::this_thread::yield();
            }
        }
    });

    uint64_t expected = 1;
    std::thread consumer([&]() {
        Payload p{};
        while (expected <= kCount) {
            if (q->try_pop(p)) {
                ASSERT_EQ(p.seq, expected);
                ASSERT_EQ(p.checksum, expected * 2654435761ULL);
                ++expected;
            } else {
                std::this_thread::yield();
            }
        }
    });

    producer.join();
    consumer.join();
    EXPECT_EQ(expected, kCount + 1);
    EXPECT_TRUE(q->empty_approx());
}

} // namespace
