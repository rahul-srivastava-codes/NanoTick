#pragma once

#include "nanotick/types.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <thread>

namespace nanotick {

/**
 * @brief Cold-path bridge callbacks connecting TelemetryServer to TradingEngine
 *        via lock-free SPSC queues (invoked strictly on the cold-path thread).
 */
struct EngineBridge {
    std::function<bool(BookTelemetrySnapshot&)> poll_book;
    std::function<bool(RiskTelemetrySnapshot&)> poll_risk;
    std::function<bool(const ControlCommand&)>  push_control;
};

/**
 * @brief Asynchronous Cold-Path WebSocket (RFC 6455) + HTTP REST Server.
 *
 * Performs synchronous socket binding in start() so port conflicts or socket
 * errors fail fast with exact section/line logging, then runs a non-blocking
 * poll/WSAPoll event loop on a dedicated background thread at ~28 FPS.
 */
class TelemetryServer {
public:
    TelemetryServer(uint16_t port, EngineBridge bridge);
    ~TelemetryServer();

    TelemetryServer(const TelemetryServer&) = delete;
    TelemetryServer& operator=(const TelemetryServer&) = delete;

    [[nodiscard]] bool start();
    void stop();

    [[nodiscard]] bool is_running() const noexcept {
        return running_.load(std::memory_order_acquire);
    }

    [[nodiscard]] uint16_t port() const noexcept { return port_; }

    [[nodiscard]] static std::string serialize_telemetry_json(
        const BookTelemetrySnapshot& book,
        const RiskTelemetrySnapshot& risk);

    [[nodiscard]] static std::string serialize_logs_json();

    [[nodiscard]] static ControlCommand parse_control_json(const std::string& json);

private:
    void run_loop();

    uint16_t port_;
    EngineBridge bridge_;
    std::atomic<bool> running_{false};
    std::uintptr_t listen_sock_{static_cast<std::uintptr_t>(-1)};
    bool wsa_initialized_{false};
    std::thread server_thread_;
};

} // namespace nanotick
