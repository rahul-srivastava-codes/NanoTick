#include "nanotick/engine.hpp"
#include "nanotick/logger.hpp"
#include "nanotick/metrics.hpp"
#include "nanotick/telemetry_server.hpp"

#include <atomic>
#include <chrono>
#include <csignal>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <string>
#include <thread>

namespace {
std::atomic<bool> g_shutdown{false};

void signal_handler(int) {
    g_shutdown.store(true, std::memory_order_release);
}

nanotick::LogLevel parse_log_level(const std::string& s) {
    if (s == "debug") return nanotick::LogLevel::Debug;
    if (s == "warn")  return nanotick::LogLevel::Warn;
    if (s == "error") return nanotick::LogLevel::Error;
    return nanotick::LogLevel::Info;
}
} // namespace

int main(int argc, char* argv[]) {
    uint16_t port = 8080;
    uint64_t rate_hz = 25000;
    std::string log_file = "logs/nanotick_engine.log";
    nanotick::LogLevel log_level = nanotick::LogLevel::Info;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--port" && i + 1 < argc) {
            port = static_cast<uint16_t>(std::atoi(argv[++i]));
        } else if (arg == "--rate" && i + 1 < argc) {
            rate_hz = static_cast<uint64_t>(std::strtoull(argv[++i], nullptr, 10));
        } else if (arg == "--log-file" && i + 1 < argc) {
            log_file = argv[++i];
        } else if (arg == "--log-level" && i + 1 < argc) {
            log_level = parse_log_level(argv[++i]);
        } else if (arg == "--help" || arg == "-h") {
            std::cout << "NanoTick Market-Making & Tick-to-Trade Engine\n"
                      << "Usage: nanotick_engine [--port <8080>] [--rate <msg/s, 0=unbounded>]\n"
                      << "                       [--log-file <path>] [--log-level <debug|info|warn|error>]\n";
            return 0;
        }
    }

    std::signal(SIGINT, signal_handler);
    std::signal(SIGTERM, signal_handler);

    nanotick::HighResTimerScope timer_scope;
    auto& logger = nanotick::AsyncLogger::instance();
    logger.configure(log_file, log_level);
    logger.start();

    NT_LOG_COLD(nanotick::LogLevel::Info, nanotick::LogSection::Main,
                "Initializing NanoTick Engine (port=%u, rate=%llu, log=%s)",
                port, static_cast<unsigned long long>(rate_hz), log_file.c_str());

    nanotick::TradingEngine<nanotick::AvellanedaStoikovStrategy> engine(rate_hz);
    nanotick::EngineBridge bridge{
        [&engine](nanotick::BookTelemetrySnapshot& b) { return engine.poll_book_telemetry(b); },
        [&engine](nanotick::RiskTelemetrySnapshot& r) { return engine.poll_risk_telemetry(r); },
        [&engine](const nanotick::ControlCommand& c) { return engine.push_control_command(c); }
    };

    nanotick::TelemetryServer server(port, std::move(bridge));
    if (!server.start()) {
        NT_LOG_COLD(nanotick::LogLevel::Fatal, nanotick::LogSection::Main,
                    "Aborting startup: TelemetryServer failed to bind port %u", port);
        logger.stop();
        return 1;
    }

    engine.start();

    NT_LOG_COLD(nanotick::LogLevel::Info, nanotick::LogSection::Main,
                "Engine online | WS: ws://127.0.0.1:%u/ws | Logs: http://127.0.0.1:%u/api/logs",
                port, port);

    while (!g_shutdown.load(std::memory_order_acquire)) {
        std::this_thread::sleep_for(std::chrono::milliseconds(100));
    }

    NT_LOG_COLD(nanotick::LogLevel::Info, nanotick::LogSection::Main, "Shutdown signal received");
    server.stop();
    engine.stop();
    logger.stop();
    return 0;
}
