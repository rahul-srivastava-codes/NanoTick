#pragma once

#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <thread>

#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
#include <intrin.h>
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
#include <x86intrin.h>
#endif

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <windows.h>
  #include <timeapi.h>
#endif

namespace nanotick {

/**
 * @brief Hardware spin-wait hint (_mm_pause on x86) to reduce pipeline stalls
 *        and power draw during wait-free SPSC polling.
 */
inline void cpu_relax() noexcept {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    _mm_pause();
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    __builtin_ia32_pause();
#else
    std::this_thread::yield();
#endif
}

/**
 * @brief RAII scope enabling 1ms OS timer resolution on Windows (fixes 15.6ms sleep jitter).
 */
class HighResTimerScope {
public:
    HighResTimerScope() noexcept {
#ifdef _WIN32
        active_ = (timeBeginPeriod(1) == TIMERR_NOERROR);
#endif
    }

    ~HighResTimerScope() noexcept {
#ifdef _WIN32
        if (active_) {
            timeEndPeriod(1);
        }
#endif
    }

    HighResTimerScope(const HighResTimerScope&) = delete;
    HighResTimerScope& operator=(const HighResTimerScope&) = delete;

private:
#ifdef _WIN32
    bool active_{false};
#endif
};

/**
 * @brief Reads hardware cycle counter (rdtsc) on x86/x64, or steady_clock ns elsewhere.
 */
inline uint64_t read_tsc() noexcept {
#if defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))
    return __rdtsc();
#elif (defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__))
    return __rdtsc();
#else
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
#endif
}

inline uint64_t steady_now_ns() noexcept {
    return static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()).count());
}

/**
 * @brief Calibrates TSC ticks to nanoseconds once at engine startup.
 */
class TscCalibrator {
public:
    TscCalibrator() noexcept {
        calibrate();
    }

    void calibrate() noexcept {
#if (defined(_MSC_VER) && (defined(_M_X64) || defined(_M_IX86))) || \
    ((defined(__GNUC__) || defined(__clang__)) && (defined(__x86_64__) || defined(__i386__)))
        const auto t0 = std::chrono::steady_clock::now();
        const uint64_t c0 = read_tsc();
        std::this_thread::sleep_for(std::chrono::milliseconds(15));
        const uint64_t c1 = read_tsc();
        const auto t1 = std::chrono::steady_clock::now();

        const double elapsed_ns = static_cast<double>(
            std::chrono::duration_cast<std::chrono::nanoseconds>(t1 - t0).count());
        const double cycles = static_cast<double>(c1 > c0 ? (c1 - c0) : 1ULL);
        ns_per_cycle_ = std::clamp(elapsed_ns / cycles, 0.05, 10.0);
#else
        ns_per_cycle_ = 1.0;
#endif
    }

    [[nodiscard]] uint64_t cycles_to_ns(uint64_t delta_cycles) const noexcept {
        const double ns = static_cast<double>(delta_cycles) * ns_per_cycle_;
        return ns >= 1.0 ? static_cast<uint64_t>(ns) : 1ULL;
    }

    [[nodiscard]] double ns_per_cycle() const noexcept { return ns_per_cycle_; }

private:
    double ns_per_cycle_{0.3};
};

/**
 * @brief Zero-allocation fixed-bucket latency histogram (1 ns to ~10 ms+).
 *
 * Sub-microsecond resolution (20 ns buckets up to 2,000 ns), 100 ns buckets up to
 * 20,000 ns, 1 us buckets up to 200,000 ns, and overflow bucket beyond.
 * Computes exact p50, p99, p99.9 percentiles in O(NumBuckets) with zero heap usage.
 */
class LatencyHistogram {
public:
    static constexpr std::size_t kFineBuckets   = 100; // [0, 2000 ns) @ 20 ns step
    static constexpr std::size_t kMedBuckets    = 180; // [2000, 20000 ns) @ 100 ns step
    static constexpr std::size_t kCoarseBuckets = 180; // [20000, 200000 ns) @ 1000 ns step
    static constexpr std::size_t kTotalBuckets  = kFineBuckets + kMedBuckets + kCoarseBuckets + 1;

    void reset() noexcept {
        buckets_.fill(0);
        count_ = 0;
        min_ns_ = UINT64_MAX;
        max_ns_ = 0;
    }

    void record_ns(uint64_t ns) noexcept {
        ++count_;
        if (ns < min_ns_) min_ns_ = ns;
        if (ns > max_ns_) max_ns_ = ns;

        std::size_t idx = 0;
        if (ns < 2000) {
            idx = ns / 20;
        } else if (ns < 20000) {
            idx = kFineBuckets + (ns - 2000) / 100;
        } else if (ns < 200000) {
            idx = kFineBuckets + kMedBuckets + (ns - 20000) / 1000;
        } else {
            idx = kTotalBuckets - 1;
        }
        ++buckets_[idx];
    }

    [[nodiscard]] uint64_t percentile_ns(double q) const noexcept {
        if (count_ == 0) {
            return 0;
        }
        const double clamped_q = std::clamp(q, 0.0, 1.0);
        uint64_t target = static_cast<uint64_t>(clamped_q * static_cast<double>(count_));
        if (target == 0) target = 1;

        uint64_t cumulative = 0;
        for (std::size_t i = 0; i < kTotalBuckets; ++i) {
            cumulative += buckets_[i];
            if (cumulative >= target) {
                return bucket_upper_bound_ns(i);
            }
        }
        return max_ns_;
    }

    [[nodiscard]] uint64_t count() const noexcept { return count_; }
    [[nodiscard]] uint64_t min_ns() const noexcept { return count_ ? min_ns_ : 0; }
    [[nodiscard]] uint64_t max_ns() const noexcept { return count_ ? max_ns_ : 0; }

private:
    [[nodiscard]] uint64_t bucket_upper_bound_ns(std::size_t idx) const noexcept {
        if (idx < kFineBuckets) {
            return (idx + 1) * 20;
        }
        if (idx < kFineBuckets + kMedBuckets) {
            return 2000 + (idx - kFineBuckets + 1) * 100;
        }
        if (idx < kFineBuckets + kMedBuckets + kCoarseBuckets) {
            return 20000 + (idx - kFineBuckets - kMedBuckets + 1) * 1000;
        }
        return max_ns_;
    }

    std::array<uint64_t, kTotalBuckets> buckets_{};
    uint64_t count_{0};
    uint64_t min_ns_{UINT64_MAX};
    uint64_t max_ns_{0};
};

} // namespace nanotick
