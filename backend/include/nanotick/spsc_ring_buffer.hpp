#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <type_traits>
#include <utility>

namespace nanotick {

/**
 * @brief Bounded, wait-free Single-Producer Single-Consumer (SPSC) lock-free ring buffer.
 *
 * Uses acquire/release memory ordering and 64-byte cache-line padding to eliminate
 * false sharing between producer and consumer cores. One slot is reserved to
 * distinguish full vs. empty without an atomic size counter, or monotonic wrapping
 * indices (Capacity power-of-2) are used so all Capacity slots are usable.
 *
 * Here we use monotonic uint64_t/size_t indices with power-of-two masking so every
 * slot in [0, Capacity) is usable and empty/full checks are single comparisons.
 */
template <typename T, std::size_t Capacity>
class SPSCRingBuffer {
    static_assert(Capacity >= 2 && (Capacity & (Capacity - 1)) == 0,
                  "SPSCRingBuffer Capacity must be a power of 2 >= 2");
    static_assert(std::is_nothrow_move_assignable_v<T> || std::is_trivially_copyable_v<T>,
                  "SPSCRingBuffer element type must be trivially copyable or nothrow move assignable");

public:
    SPSCRingBuffer() noexcept = default;
    SPSCRingBuffer(const SPSCRingBuffer&) = delete;
    SPSCRingBuffer& operator=(const SPSCRingBuffer&) = delete;

    [[nodiscard]] static constexpr std::size_t capacity() noexcept { return Capacity; }

    /**
     * @brief Producer-only: attempts to enqueue an item without blocking.
     * @return true if pushed, false if buffer is full.
     */
    [[nodiscard]] bool try_push(const T& item) noexcept {
        const std::size_t w = write_idx_.load(std::memory_order_relaxed);
        if (w - cached_read_idx_ == Capacity) {
            cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
            if (w - cached_read_idx_ == Capacity) {
                return false;
            }
        }
        buffer_[w & kMask] = item;
        write_idx_.store(w + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Producer-only: move-enqueue overload.
     */
    [[nodiscard]] bool try_push(T&& item) noexcept {
        const std::size_t w = write_idx_.load(std::memory_order_relaxed);
        if (w - cached_read_idx_ == Capacity) {
            cached_read_idx_ = read_idx_.load(std::memory_order_acquire);
            if (w - cached_read_idx_ == Capacity) {
                return false;
            }
        }
        buffer_[w & kMask] = std::move(item);
        write_idx_.store(w + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Consumer-only: attempts to dequeue an item without blocking.
     * @return true if popped into out, false if buffer is empty.
     */
    [[nodiscard]] bool try_pop(T& out) noexcept {
        const std::size_t r = read_idx_.load(std::memory_order_relaxed);
        if (cached_write_idx_ == r) {
            cached_write_idx_ = write_idx_.load(std::memory_order_acquire);
            if (cached_write_idx_ == r) {
                return false;
            }
        }
        out = std::move(buffer_[r & kMask]);
        read_idx_.store(r + 1, std::memory_order_release);
        return true;
    }

    /**
     * @brief Approximate occupancy safe for monitoring/telemetry from any thread.
     */
    [[nodiscard]] std::size_t size_approx() const noexcept {
        const std::size_t w = write_idx_.load(std::memory_order_acquire);
        const std::size_t r = read_idx_.load(std::memory_order_acquire);
        return w >= r ? (w - r) : 0;
    }

    [[nodiscard]] double utilization_pct() const noexcept {
        return (static_cast<double>(size_approx()) * 100.0) / static_cast<double>(Capacity);
    }

    [[nodiscard]] bool empty_approx() const noexcept {
        return size_approx() == 0;
    }

private:
    static constexpr std::size_t kMask = Capacity - 1;
    static constexpr std::size_t kCacheLine = 64;

    alignas(kCacheLine) std::atomic<std::size_t> write_idx_{0};
    alignas(kCacheLine) std::size_t cached_read_idx_{0};

    alignas(kCacheLine) std::atomic<std::size_t> read_idx_{0};
    alignas(kCacheLine) std::size_t cached_write_idx_{0};

    alignas(kCacheLine) std::array<T, Capacity> buffer_{};
};

} // namespace nanotick
