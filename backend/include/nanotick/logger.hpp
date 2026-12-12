#pragma once

#include "nanotick/metrics.hpp"
#include "nanotick/spsc_ring_buffer.hpp"

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace nanotick {

enum class LogLevel : uint8_t {
    Debug = 0,
    Info  = 1,
    Warn  = 2,
    Error = 3,
    Fatal = 4
};

enum class LogSection : uint8_t {
    Main = 0,
    FeedHandler,
    OrderBook,
    Strategy,
    RiskEngine,
    SpscQueue,
    SlabPool,
    TelemetryNet,
    Engine
};

inline constexpr const char* log_level_str(LogLevel lvl) noexcept {
    switch (lvl) {
        case LogLevel::Debug: return "DEBUG";
        case LogLevel::Info:  return "INFO";
        case LogLevel::Warn:  return "WARN";
        case LogLevel::Error: return "ERROR";
        case LogLevel::Fatal: return "FATAL";
    }
    return "INFO";
}

inline constexpr const char* log_section_str(LogSection sec) noexcept {
    switch (sec) {
        case LogSection::Main:         return "MAIN";
        case LogSection::FeedHandler:  return "FEED_HANDLER";
        case LogSection::OrderBook:    return "ORDER_BOOK";
        case LogSection::Strategy:     return "STRATEGY";
        case LogSection::RiskEngine:   return "RISK_ENGINE";
        case LogSection::SpscQueue:    return "SPSC_QUEUE";
        case LogSection::SlabPool:     return "SLAB_POOL";
        case LogSection::TelemetryNet: return "TELEMETRY_NET";
        case LogSection::Engine:       return "ENGINE";
    }
    return "UNKNOWN";
}

/**
 * @brief Fixed-size POD log record safe for wait-free hot-path SPSC transport.
 */
struct LogRecord {
    uint64_t   ts_ns{0};
    LogLevel   level{LogLevel::Info};
    LogSection section{LogSection::Engine};
    uint32_t   line{0};
    char       file[32]{};
    char       message[128]{};
};

inline const char* extract_basename(const char* path) noexcept {
    if (!path) return "unknown";
    const char* last = path;
    for (const char* p = path; *p != '\0'; ++p) {
        if (*p == '/' || *p == '\\') {
            last = p + 1;
        }
    }
    return last;
}

inline void copy_truncated(char* dst, std::size_t dst_cap, const char* src) noexcept {
    if (dst_cap == 0) return;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    std::size_t i = 0;
    while (i + 1 < dst_cap && src[i] != '\0') {
        dst[i] = src[i];
        ++i;
    }
    dst[i] = '\0';
}

/**
 * @brief Lock-free, zero-allocation logger handle bound to a single hot-path thread.
 */
class HotPathLogger {
public:
    static constexpr std::size_t kQueueCap = 256;
    using QueueType = SPSCRingBuffer<LogRecord, kQueueCap>;

    explicit HotPathLogger(QueueType* queue = nullptr) noexcept : queue_(queue) {}

    void bind_queue(QueueType* queue) noexcept { queue_ = queue; }

    void log(LogLevel lvl,
             LogSection sec,
             const char* file,
             uint32_t line,
             const char* fmt,
             ...) noexcept {
        if (queue_ == nullptr) return;
        LogRecord rec{};
        rec.ts_ns = steady_now_ns();
        rec.level = lvl;
        rec.section = sec;
        rec.line = line;
        copy_truncated(rec.file, sizeof(rec.file), extract_basename(file));

        va_list args;
        va_start(args, fmt);
        std::vsnprintf(rec.message, sizeof(rec.message), fmt, args);
        va_end(args);

        if (!queue_->try_push(rec)) {
            dropped_.fetch_add(1, std::memory_order_relaxed);
        }
    }

    [[nodiscard]] uint64_t dropped_count() const noexcept {
        return dropped_.load(std::memory_order_relaxed);
    }

private:
    QueueType* queue_{nullptr};
    std::atomic<uint64_t> dropped_{0};
};

/**
 * @brief Cold-path asynchronous logger draining hot-path SPSC log queues and
 *        cold-path log calls to console, rotating/persistent file, and UI snapshots.
 */
class AsyncLogger {
public:
    static constexpr std::size_t kRecentRingCap = 32;

    static AsyncLogger& instance();

    void configure(const std::string& log_file_path, LogLevel min_level = LogLevel::Info);
    void start();
    void stop();

    void register_hot_queue(HotPathLogger::QueueType* q);
    void unregister_hot_queue(HotPathLogger::QueueType* q);

    void log_cold(LogLevel lvl,
                  LogSection sec,
                  const char* file,
                  uint32_t line,
                  const char* fmt,
                  ...);

    /**
     * @brief Drains pending hot-path records immediately (called by flush thread or tests).
     */
    void drain_once();

    /**
     * @brief Returns up to kRecentRingCap recent log records (newest first) for UI/REST.
     */
    std::vector<LogRecord> recent_logs() const;

    [[nodiscard]] uint64_t error_count() const noexcept {
        return error_count_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] uint64_t warn_count() const noexcept {
        return warn_count_.load(std::memory_order_relaxed);
    }

    [[nodiscard]] std::string log_file_path() const;

private:
    AsyncLogger() = default;
    ~AsyncLogger();

    void write_record_locked(const LogRecord& rec);

    mutable std::mutex mutex_;
    std::vector<HotPathLogger::QueueType*> hot_queues_;
    std::array<LogRecord, kRecentRingCap> recent_ring_{};
    std::size_t recent_head_{0};
    std::size_t recent_count_{0};

    std::string log_path_{"logs/nanotick_engine.log"};
    std::ofstream file_stream_;
    LogLevel min_level_{LogLevel::Info};
    std::atomic<bool> running_{false};
    std::thread flush_thread_;

    std::atomic<uint64_t> error_count_{0};
    std::atomic<uint64_t> warn_count_{0};
};

} // namespace nanotick

#define NT_LOG_COLD(lvl, sec, fmt, ...) \
    ::nanotick::AsyncLogger::instance().log_cold((lvl), (sec), __FILE__, static_cast<uint32_t>(__LINE__), (fmt), ##__VA_ARGS__)

#define NT_LOG_HOT(hot_logger, lvl, sec, fmt, ...) \
    (hot_logger).log((lvl), (sec), __FILE__, static_cast<uint32_t>(__LINE__), (fmt), ##__VA_ARGS__)
