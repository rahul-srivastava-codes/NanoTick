#include "nanotick/engine.hpp"
#include "nanotick/logger.hpp"
#include "nanotick/telemetry_server.hpp"

#include <gtest/gtest.h>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using TestSocket = SOCKET;
  static constexpr TestSocket kInvalidTestSock = INVALID_SOCKET;
  static void test_close_sock(TestSocket s) { closesocket(s); }
#else
  #include <arpa/inet.h>
  #include <netinet/in.h>
  #include <sys/socket.h>
  #include <unistd.h>
  using TestSocket = int;
  static constexpr TestSocket kInvalidTestSock = -1;
  static void test_close_sock(TestSocket s) { close(s); }
#endif

namespace {

using namespace nanotick;

TestSocket connect_tcp(uint16_t port) {
    TestSocket s = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (s == kInvalidTestSock) return kInvalidTestSock;

#ifdef _WIN32
    DWORD timeout_ms = 3000;
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeout_ms), sizeof(timeout_ms));
#else
    timeval tv{3, 0};
    setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(port);
    inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

    if (::connect(s, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        test_close_sock(s);
        return kInvalidTestSock;
    }
    return s;
}

bool send_all(TestSocket s, const void* data, std::size_t len) {
    const char* ptr = static_cast<const char*>(data);
    std::size_t sent_total = 0;
    while (sent_total < len) {
        const int n = ::send(s, ptr + sent_total, static_cast<int>(len - sent_total), 0);
        if (n <= 0) return false;
        sent_total += static_cast<std::size_t>(n);
    }
    return true;
}

std::string http_request(uint16_t port, const std::string& raw_req) {
    TestSocket s = connect_tcp(port);
    if (s == kInvalidTestSock) return {};
    if (!send_all(s, raw_req.data(), raw_req.size())) {
        test_close_sock(s);
        return {};
    }
    std::string resp;
    char buf[4096];
    while (true) {
        const int n = ::recv(s, buf, sizeof(buf), 0);
        if (n <= 0) break;
        resp.append(buf, static_cast<std::size_t>(n));
    }
    test_close_sock(s);
    return resp;
}

bool read_exact(TestSocket s, uint8_t* dst, std::size_t len) {
    std::size_t got = 0;
    while (got < len) {
        const int n = ::recv(s, reinterpret_cast<char*>(dst + got), static_cast<int>(len - got), 0);
        if (n <= 0) return false;
        got += static_cast<std::size_t>(n);
    }
    return true;
}

bool read_ws_text_frame(TestSocket s, std::string& out_payload) {
    uint8_t hdr[2]{};
    if (!read_exact(s, hdr, 2)) return false;
    uint64_t len = hdr[1] & 0x7FU;
    if (len == 126) {
        uint8_t ext[2]{};
        if (!read_exact(s, ext, 2)) return false;
        len = (static_cast<uint64_t>(ext[0]) << 8) | ext[1];
    } else if (len == 127) {
        uint8_t ext[8]{};
        if (!read_exact(s, ext, 8)) return false;
        len = 0;
        for (int i = 0; i < 8; ++i) len = (len << 8) | ext[i];
    }
    out_payload.resize(static_cast<std::size_t>(len));
    if (len > 0) {
        return read_exact(s, reinterpret_cast<uint8_t*>(out_payload.data()), static_cast<std::size_t>(len));
    }
    return true;
}

bool send_masked_ws_text(TestSocket s, const std::string& text) {
    std::vector<uint8_t> frame;
    frame.push_back(0x81); // FIN + text
    const std::size_t len = text.size();
    if (len <= 125) {
        frame.push_back(static_cast<uint8_t>(0x80U | len));
    } else {
        frame.push_back(0x80U | 126U);
        frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        frame.push_back(static_cast<uint8_t>(len & 0xFF));
    }
    const std::array<uint8_t, 4> mask{0x12, 0x34, 0x56, 0x78};
    frame.insert(frame.end(), mask.begin(), mask.end());
    for (std::size_t i = 0; i < len; ++i) {
        frame.push_back(static_cast<uint8_t>(text[i]) ^ mask[i & 3]);
    }
    return send_all(s, frame.data(), frame.size());
}

TEST(EndToEndServerTest, RestAndWebSocketBidirectionalControlFlow) {
    constexpr uint16_t kPort = 19102;
    auto& logger = AsyncLogger::instance();
    logger.start();

    TradingEngine<AvellanedaStoikovStrategy> engine(25000);
    EngineBridge bridge{
        [&engine](BookTelemetrySnapshot& b) { return engine.poll_book_telemetry(b); },
        [&engine](RiskTelemetrySnapshot& r) { return engine.poll_risk_telemetry(r); },
        [&engine](const ControlCommand& c) { return engine.push_control_command(c); }
    };

    TelemetryServer server(kPort, std::move(bridge));
    ASSERT_TRUE(server.start());
    engine.start();
    std::this_thread::sleep_for(std::chrono::milliseconds(200));

    // 1. REST Health Check
    const std::string health_resp = http_request(
        kPort,
        "GET /api/health HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    EXPECT_NE(health_resp.find("200 OK"), std::string::npos);
    EXPECT_NE(health_resp.find("\"engine\":\"nanotick\""), std::string::npos);

    // 2. REST Control Injection (gamma + sequence gap)
    const std::string ctrl_body = R"({"gamma":0.22,"inject_seq_gap":true})";
    const std::string ctrl_req =
        "POST /api/control HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Type: application/json\r\n"
        "Content-Length: " + std::to_string(ctrl_body.size()) + "\r\nConnection: close\r\n\r\n" + ctrl_body;
    const std::string ctrl_resp = http_request(kPort, ctrl_req);
    EXPECT_NE(ctrl_resp.find("200 OK"), std::string::npos);
    EXPECT_NE(ctrl_resp.find("{\"ok\":true}"), std::string::npos);

    // 3. REST Diagnostics Logs Check
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    const std::string logs_resp = http_request(
        kPort,
        "GET /api/logs HTTP/1.1\r\nHost: 127.0.0.1\r\nConnection: close\r\n\r\n");
    EXPECT_NE(logs_resp.find("200 OK"), std::string::npos);
    EXPECT_NE(logs_resp.find("TELEMETRY_NET"), std::string::npos);

    // 4. Real RFC 6455 WebSocket Handshake + Bidirectional Streaming
    TestSocket ws = connect_tcp(kPort);
    ASSERT_NE(ws, kInvalidTestSock);

    const std::string ws_req =
        "GET /ws HTTP/1.1\r\n"
        "Host: 127.0.0.1:19102\r\n"
        "Upgrade: websocket\r\n"
        "Connection: Upgrade\r\n"
        "Sec-WebSocket-Key: dGhlIHNhbXBsZSBub25jZQ==\r\n"
        "Sec-WebSocket-Version: 13\r\n\r\n";
    ASSERT_TRUE(send_all(ws, ws_req.data(), ws_req.size()));

    std::string hs_buf;
    char ch = 0;
    while (hs_buf.find("\r\n\r\n") == std::string::npos && hs_buf.size() < 2048) {
        const int n = ::recv(ws, &ch, 1, 0);
        ASSERT_GT(n, 0);
        hs_buf.push_back(ch);
    }
    EXPECT_NE(hs_buf.find("101 Switching Protocols"), std::string::npos);
    EXPECT_NE(hs_buf.find("s3pPLMBiTxaQ9kYGzzhZRbK+xOo="), std::string::npos);

    // Send masked WS control frame to enable volatility_shock
    ASSERT_TRUE(send_masked_ws_text(ws, R"({"volatility_shock":true,"kappa":3.1})"));

    bool saw_live_update = false;
    for (int frame_idx = 0; frame_idx < 15; ++frame_idx) {
        std::string json_frame;
        ASSERT_TRUE(read_ws_text_frame(ws, json_frame));
        if (json_frame.find("\"gamma\":0.2200") != std::string::npos &&
            json_frame.find("\"volatility_shock\":true") != std::string::npos &&
            json_frame.find("\"bids\":[{") != std::string::npos &&
            json_frame.find("\"asks\":[{") != std::string::npos) {
            saw_live_update = true;
            break;
        }
    }
    EXPECT_TRUE(saw_live_update);

    test_close_sock(ws);
    server.stop();
    engine.stop();
    logger.stop();
}

} // namespace
