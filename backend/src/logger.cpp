#include "nanotick/logger.hpp"

#include <algorithm>
#include <chrono>
#include <ctime>
#include <filesystem>
#include <iostream>

namespace nanotick {

AsyncLogger& AsyncLogger::instance() {
    static AsyncLogger inst;
    return inst;
}

AsyncLogger::~AsyncLogger() {
    stop();
}

void AsyncLogger::configure(const std::string& log_file_path, LogLevel min_level) {
    std::lock_guard<std::mutex> lock(mutex_);
    log_path_ = log_file_path;
    min_level_ = min_level;

    if (file_stream_.is_open()) {
        file_stream_.close();
    }
    if (!log_path_.empty()) {
        std::error_code ec;
        const std::filesystem::path p(log_path_);
        if (p.has_parent_path()) {
            std::filesystem::create_directories(p.parent_path(), ec);
        }
        file_stream_.open(log_path_, std::ios::out | std::ios::app);
    }
}

void AsyncLogger::start() {
    if (running_.exchange(true, std::memory_order_acq_rel)) {
        return;
    }
    flush_thread_ = std::thread([this]() {
        while (running_.load(std::memory_order_acquire)) {
            drain_once();
            std::this_thread::sleep_for(std::chrono::milliseconds(15));
        }
        drain_once();
    });
}

void AsyncLogger::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (flush_thread_.joinable()) {
        flush_thread_.join();
    }
    std::lock_guard<std::mutex> lock(mutex_);
    if (file_stream_.is_open()) {
        file_stream_.flush();
    }
}

void AsyncLogger::register_hot_queue(HotPathLogger::QueueType* q) {
    if (!q) return;
    std::lock_guard<std::mutex> lock(mutex_);
    if (std::find(hot_queues_.begin(), hot_queues_.end(), q) == hot_queues_.end()) {
        hot_queues_.push_back(q);
    }
}

void AsyncLogger::unregister_hot_queue(HotPathLogger::QueueType* q) {
    if (!q) return;
    std::lock_guard<std::mutex> lock(mutex_);
    hot_queues_.erase(std::remove(hot_queues_.begin(), hot_queues_.end(), q), hot_queues_.end());
}

void AsyncLogger::log_cold(LogLevel lvl,
                           LogSection sec,
                           const char* file,
                           uint32_t line,
                           const char* fmt,
                           ...) {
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

    std::lock_guard<std::mutex> lock(mutex_);
    write_record_locked(rec);
}

void AsyncLogger::drain_once() {
    std::lock_guard<std::mutex> lock(mutex_);
    LogRecord rec{};
    for (auto* q : hot_queues_) {
        if (!q) continue;
        while (q->try_pop(rec)) {
            write_record_locked(rec);
        }
    }
    if (file_stream_.is_open()) {
        file_stream_.flush();
    }
}

std::vector<LogRecord> AsyncLogger::recent_logs() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<LogRecord> out;
    out.reserve(recent_count_);
    for (std::size_t i = 0; i < recent_count_; ++i) {
        const std::size_t idx = (recent_head_ + kRecentRingCap - 1 - i) % kRecentRingCap;
        out.push_back(recent_ring_[idx]);
    }
    return out;
}

std::string AsyncLogger::log_file_path() const {
    std::lock_guard<std::mutex> lock(mutex_);
    return log_path_;
}

void AsyncLogger::write_record_locked(const LogRecord& rec) {
    if (rec.level == LogLevel::Error || rec.level == LogLevel::Fatal) {
        error_count_.fetch_add(1, std::memory_order_relaxed);
    } else if (rec.level == LogLevel::Warn) {
        warn_count_.fetch_add(1, std::memory_order_relaxed);
    }

    if (static_cast<uint8_t>(rec.level) < static_cast<uint8_t>(min_level_)) {
        return;
    }

    // Store in recent ring buffer for UI / REST diagnostics
    recent_ring_[recent_head_] = rec;
    recent_head_ = (recent_head_ + 1) % kRecentRingCap;
    if (recent_count_ < kRecentRingCap) {
        ++recent_count_;
    }

    // Wall-clock timestamp for console/file trace
    const auto now = std::chrono::system_clock::now();
    const auto now_time_t = std::chrono::system_clock::to_time_t(now);
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
                        now.time_since_epoch()) %
                    1000;
    std::tm tm_buf{};
#ifdef _WIN32
    localtime_s(&tm_buf, &now_time_t);
#else
    localtime_r(&now_time_t, &tm_buf);
#endif

    char line_buf[320];
    const int n = std::snprintf(
        line_buf,
        sizeof(line_buf),
        "%04d-%02d-%02d %02d:%02d:%02d.%03lld [%-5s] [%-13s] [%s:%u] %s\n",
        tm_buf.tm_year + 1900,
        tm_buf.tm_mon + 1,
        tm_buf.tm_mday,
        tm_buf.tm_hour,
        tm_buf.tm_min,
        tm_buf.tm_sec,
        static_cast<long long>(ms.count()),
        log_level_str(rec.level),
        log_section_str(rec.section),
        rec.file,
        rec.line,
        rec.message);

    if (n > 0) {
        if (file_stream_.is_open()) {
            file_stream_.write(line_buf, n);
        }
        if (rec.level >= LogLevel::Warn) {
            std::cerr.write(line_buf, n);
        } else {
            std::cout.write(line_buf, n);
        }
    }
}

} // namespace nanotick
