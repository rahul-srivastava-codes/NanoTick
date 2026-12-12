#include "nanotick/telemetry_server.hpp"
#include "nanotick/logger.hpp"
#include "nanotick/metrics.hpp"

#include <algorithm>
#include <array>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#ifdef _WIN32
  #ifndef WIN32_LEAN_AND_MEAN
    #define WIN32_LEAN_AND_MEAN
  #endif
  #include <winsock2.h>
  #include <ws2tcpip.h>
  using SocketHandle = SOCKET;
  static constexpr SocketHandle kInvalidSocket = INVALID_SOCKET;
  static int close_socket(SocketHandle s) { return closesocket(s); }
  static int set_nonblocking(SocketHandle s) {
      u_long mode = 1;
      return ioctlsocket(s, FIONBIO, &mode);
  }
  static int last_sock_err() { return WSAGetLastError(); }
#else
  #include <arpa/inet.h>
  #include <errno.h>
  #include <fcntl.h>
  #include <netinet/in.h>
  #include <netinet/tcp.h>
  #include <poll.h>
  #include <sys/socket.h>
  #include <unistd.h>
  using SocketHandle = int;
  static constexpr SocketHandle kInvalidSocket = -1;
  static int close_socket(SocketHandle s) { return close(s); }
  static int set_nonblocking(SocketHandle s) {
      int flags = fcntl(s, F_GETFL, 0);
      if (flags < 0) return -1;
      return fcntl(s, F_SETFL, flags | O_NONBLOCK);
  }
  static int last_sock_err() { return errno; }
#endif

namespace nanotick {
namespace {

inline uint32_t rol32(uint32_t v, int bits) noexcept {
    return (v << bits) | (v >> (32 - bits));
}

std::array<uint8_t, 20> sha1_digest(const std::string& input) {
    uint32_t h0 = 0x67452301U;
    uint32_t h1 = 0xEFCDAB89U;
    uint32_t h2 = 0x98BADCFEU;
    uint32_t h3 = 0x10325476U;
    uint32_t h4 = 0xC3D2E1F0U;

    std::vector<uint8_t> msg(input.begin(), input.end());
    const uint64_t bit_len = static_cast<uint64_t>(msg.size()) * 8ULL;
    msg.push_back(0x80);
    while ((msg.size() % 64) != 56) {
        msg.push_back(0x00);
    }
    for (int i = 7; i >= 0; --i) {
        msg.push_back(static_cast<uint8_t>((bit_len >> (i * 8)) & 0xFF));
    }

    for (std::size_t chunk = 0; chunk < msg.size(); chunk += 64) {
        uint32_t w[80]{};
        for (int i = 0; i < 16; ++i) {
            w[i] = (static_cast<uint32_t>(msg[chunk + i * 4]) << 24) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 1]) << 16) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 2]) << 8) |
                   (static_cast<uint32_t>(msg[chunk + i * 4 + 3]));
        }
        for (int i = 16; i < 80; ++i) {
            w[i] = rol32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        }

        uint32_t a = h0, b = h1, c = h2, d = h3, e = h4;
        for (int i = 0; i < 80; ++i) {
            uint32_t f = 0, k = 0;
            if (i < 20) {
                f = (b & c) | ((~b) & d);
                k = 0x5A827999U;
            } else if (i < 40) {
                f = b ^ c ^ d;
                k = 0x6ED9EBA1U;
            } else if (i < 60) {
                f = (b & c) | (b & d) | (c & d);
                k = 0x8F1BBCDCU;
            } else {
                f = b ^ c ^ d;
                k = 0xCA62C1D6U;
            }
            const uint32_t temp = rol32(a, 5) + f + e + k + w[i];
            e = d;
            d = c;
            c = rol32(b, 30);
            b = a;
            a = temp;
        }
        h0 += a;
        h1 += b;
        h2 += c;
        h3 += d;
        h4 += e;
    }

    std::array<uint8_t, 20> out{};
    const uint32_t hs[5] = {h0, h1, h2, h3, h4};
    for (int i = 0; i < 5; ++i) {
        out[i * 4 + 0] = static_cast<uint8_t>((hs[i] >> 24) & 0xFF);
        out[i * 4 + 1] = static_cast<uint8_t>((hs[i] >> 16) & 0xFF);
        out[i * 4 + 2] = static_cast<uint8_t>((hs[i] >> 8) & 0xFF);
        out[i * 4 + 3] = static_cast<uint8_t>(hs[i] & 0xFF);
    }
    return out;
}

std::string base64_encode(const uint8_t* data, std::size_t len) {
    static constexpr char kTable[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (std::size_t i = 0; i < len; i += 3) {
        const uint32_t b0 = data[i];
        const uint32_t b1 = (i + 1 < len) ? data[i + 1] : 0;
        const uint32_t b2 = (i + 2 < len) ? data[i + 2] : 0;
        const uint32_t triple = (b0 << 16) | (b1 << 8) | b2;

        out.push_back(kTable[(triple >> 18) & 0x3F]);
        out.push_back(kTable[(triple >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTable[(triple >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kTable[triple & 0x3F] : '=');
    }
    return out;
}

std::string compute_ws_accept(const std::string& client_key) {
    static constexpr char kWsGuid[] = "258EAFA5-E914-47DA-95CA-C5AB0DC85B11";
    const auto digest = sha1_digest(client_key + kWsGuid);
    return base64_encode(digest.data(), digest.size());
}

std::string to_lower_ascii(std::string s) {
    for (char& ch : s) {
        ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    }
    return s;
}

std::string trim_ascii(const std::string& s) {
    std::size_t start = 0;
    while (start < s.size() && (s[start] == ' ' || s[start] == '\t' || s[start] == '\r')) {
        ++start;
    }
    std::size_t end = s.size();
    while (end > start && (s[end - 1] == ' ' || s[end - 1] == '\t' || s[end - 1] == '\r')) {
        --end;
    }
    return s.substr(start, end - start);
}

void append_json_escaped(std::string& out, const char* str) {
    out.push_back('"');
    if (str) {
        for (const char* p = str; *p != '\0'; ++p) {
            const char ch = *p;
            if (ch == '"' || ch == '\\') {
                out.push_back('\\');
                out.push_back(ch);
            } else if (ch == '\n') {
                out += "\\n";
            } else if (ch == '\r') {
                out += "\\r";
            } else if (ch == '\t') {
                out += "\\t";
            } else if (static_cast<unsigned char>(ch) >= 0x20) {
                out.push_back(ch);
            }
        }
    }
    out.push_back('"');
}

std::vector<uint8_t> encode_ws_frame(uint8_t opcode, const std::string& payload) {
    std::vector<uint8_t> frame;
    const std::size_t len = payload.size();
    frame.reserve(len + 10);
    frame.push_back(static_cast<uint8_t>(0x80U | (opcode & 0x0FU)));

    if (len <= 125) {
        frame.push_back(static_cast<uint8_t>(len));
    } else if (len <= 65535) {
        frame.push_back(126);
        frame.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
        frame.push_back(static_cast<uint8_t>(len & 0xFF));
    } else {
        frame.push_back(127);
        const uint64_t len64 = static_cast<uint64_t>(len);
        for (int i = 7; i >= 0; --i) {
            frame.push_back(static_cast<uint8_t>((len64 >> (i * 8)) & 0xFF));
        }
    }
    frame.insert(frame.end(), payload.begin(), payload.end());
    return frame;
}

struct ClientConn {
    SocketHandle sock{kInvalidSocket};
    bool         is_websocket{false};
    bool         closed{false};
    std::string  rx_buf;
    std::vector<uint8_t> tx_buf;
};

void queue_http_response(ClientConn& c,
                         int status_code,
                         const char* status_text,
                         const std::string& content_type,
                         const std::string& body) {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status_code << " " << status_text << "\r\n"
        << "Access-Control-Allow-Origin: *\r\n"
        << "Access-Control-Allow-Methods: GET, POST, OPTIONS\r\n"
        << "Access-Control-Allow-Headers: Content-Type\r\n"
        << "Content-Type: " << content_type << "\r\n"
        << "Content-Length: " << body.size() << "\r\n"
        << "Connection: close\r\n\r\n"
        << body;
    const std::string resp = oss.str();
    c.tx_buf.insert(c.tx_buf.end(), resp.begin(), resp.end());
}

bool extract_json_number(const std::string& json, const char* key, double& out) {
    const std::string pattern = std::string("\"") + key + "\"";
    const auto pos = json.find(pattern);
    if (pos == std::string::npos) return false;
    const auto colon = json.find(':', pos + pattern.size());
    if (colon == std::string::npos) return false;
    std::size_t idx = colon + 1;
    while (idx < json.size() && std::isspace(static_cast<unsigned char>(json[idx]))) {
        ++idx;
    }
    if (idx >= json.size()) return false;
    char* end_ptr = nullptr;
    const double val = std::strtod(json.c_str() + idx, &end_ptr);
    if (end_ptr == json.c_str() + idx) return false;
    out = val;
    return true;
}

bool extract_json_bool(const std::string& json, const char* key, bool& out) {
    const std::string pattern = std::string("\"") + key + "\"";
    const auto pos = json.find(pattern);
    if (pos == std::string::npos) return false;
    const auto colon = json.find(':', pos + pattern.size());
    if (colon == std::string::npos) return false;
    std::size_t idx = colon + 1;
    while (idx < json.size() && std::isspace(static_cast<unsigned char>(json[idx]))) {
        ++idx;
    }
    if (json.compare(idx, 4, "true") == 0) {
        out = true;
        return true;
    }
    if (json.compare(idx, 5, "false") == 0) {
        out = false;
        return true;
    }
    return false;
}

void append_logs_array(std::string& out, std::size_t max_entries) {
    const auto logs = AsyncLogger::instance().recent_logs();
    const std::size_t count = std::min(max_entries, logs.size());
    char buf[128];
    out += '[';
    for (std::size_t i = 0; i < count; ++i) {
        if (i > 0) out += ',';
        const auto& r = logs[i];
        out += "{\"ts\":";
        const int n = std::snprintf(buf, sizeof(buf), "%llu", static_cast<unsigned long long>(r.ts_ns));
        if (n > 0) out.append(buf, static_cast<std::size_t>(n));
        out += ",\"level\":";
        append_json_escaped(out, log_level_str(r.level));
        out += ",\"section\":";
        append_json_escaped(out, log_section_str(r.section));
        out += ",\"file\":";
        append_json_escaped(out, r.file);
        out += ",\"line\":";
        const int ln = std::snprintf(buf, sizeof(buf), "%u", r.line);
        if (ln > 0) out.append(buf, static_cast<std::size_t>(ln));
        out += ",\"msg\":";
        append_json_escaped(out, r.message);
        out += '}';
    }
    out += ']';
}

} // namespace

TelemetryServer::TelemetryServer(uint16_t port, EngineBridge bridge)
    : port_(port), bridge_(std::move(bridge)) {}

TelemetryServer::~TelemetryServer() {
    stop();
}

bool TelemetryServer::start() {
    if (running_.load(std::memory_order_acquire)) {
        return true;
    }

#ifdef _WIN32
    WSADATA wsa{};
    const int wsa_rc = WSAStartup(MAKEWORD(2, 2), &wsa);
    if (wsa_rc != 0) {
        NT_LOG_COLD(LogLevel::Error, LogSection::TelemetryNet,
                    "WSAStartup() failed (err=%d)", wsa_rc);
        return false;
    }
    wsa_initialized_ = true;
#endif

    SocketHandle sock = ::socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == kInvalidSocket) {
        NT_LOG_COLD(LogLevel::Error, LogSection::TelemetryNet,
                    "socket() failed (err=%d)", last_sock_err());
#ifdef _WIN32
        WSACleanup();
        wsa_initialized_ = false;
#endif
        return false;
    }

    int opt = 1;
#ifdef _WIN32
    setsockopt(sock, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&opt), sizeof(opt));
#else
    setsockopt(sock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));
#endif
    if (set_nonblocking(sock) != 0) {
        NT_LOG_COLD(LogLevel::Warn, LogSection::TelemetryNet,
                    "Failed to set non-blocking mode on listen socket (err=%d)", last_sock_err());
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port_);

    if (::bind(sock, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) != 0) {
        NT_LOG_COLD(LogLevel::Fatal, LogSection::TelemetryNet,
                    "bind() failed on port %u (err=%d) - port may already be in use",
                    port_, last_sock_err());
        close_socket(sock);
#ifdef _WIN32
        WSACleanup();
        wsa_initialized_ = false;
#endif
        return false;
    }

    if (::listen(sock, 16) != 0) {
        NT_LOG_COLD(LogLevel::Fatal, LogSection::TelemetryNet,
                    "listen() failed on port %u (err=%d)", port_, last_sock_err());
        close_socket(sock);
#ifdef _WIN32
        WSACleanup();
        wsa_initialized_ = false;
#endif
        return false;
    }

    listen_sock_ = static_cast<std::uintptr_t>(sock);
    running_.store(true, std::memory_order_release);
    NT_LOG_COLD(LogLevel::Info, LogSection::TelemetryNet,
                "WebSocket/REST telemetry server listening on 0.0.0.0:%u", port_);
    server_thread_ = std::thread(&TelemetryServer::run_loop, this);
    return true;
}

void TelemetryServer::stop() {
    if (!running_.exchange(false, std::memory_order_acq_rel)) {
        return;
    }
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
    const SocketHandle sock = static_cast<SocketHandle>(listen_sock_);
    if (sock != kInvalidSocket) {
        close_socket(sock);
        listen_sock_ = static_cast<std::uintptr_t>(kInvalidSocket);
    }
#ifdef _WIN32
    if (wsa_initialized_) {
        WSACleanup();
        wsa_initialized_ = false;
    }
#endif
    NT_LOG_COLD(LogLevel::Info, LogSection::TelemetryNet, "Telemetry server stopped");
}

ControlCommand TelemetryServer::parse_control_json(const std::string& json) {
    ControlCommand cmd{};
    double num = 0.0;
    bool flag = false;

    if (extract_json_number(json, "gamma", num)) {
        cmd.has_gamma = true;
        cmd.gamma = num;
    }
    if (extract_json_number(json, "kappa", num)) {
        cmd.has_kappa = true;
        cmd.kappa = num;
    }
    if (extract_json_number(json, "base_spread_ticks", num)) {
        cmd.has_base_spread = true;
        cmd.base_spread_ticks = static_cast<int64_t>(num);
    }
    if (extract_json_number(json, "max_inventory", num)) {
        cmd.has_max_inventory = true;
        cmd.max_inventory = static_cast<int64_t>(num);
    }
    if (extract_json_number(json, "max_order_size", num)) {
        cmd.has_max_order_size = true;
        cmd.max_order_size = static_cast<uint32_t>(std::max(1.0, num));
    }
    if (extract_json_number(json, "quote_size", num)) {
        cmd.has_quote_size = true;
        cmd.quote_size = static_cast<uint32_t>(std::max(1.0, num));
    }
    if (extract_json_number(json, "max_orders_per_sec", num)) {
        cmd.has_max_orders_per_sec = true;
        cmd.max_orders_per_sec = static_cast<uint32_t>(std::max(1.0, num));
    }
    if (extract_json_bool(json, "volatility_shock", flag)) {
        cmd.has_volatility_shock = true;
        cmd.volatility_shock = flag;
    }
    if (extract_json_bool(json, "feed_running", flag)) {
        cmd.has_feed_running = true;
        cmd.feed_running = flag;
    }
    if (extract_json_bool(json, "inject_seq_gap", flag) && flag) {
        cmd.inject_seq_gap = true;
    }
    if (extract_json_bool(json, "reset_stats", flag) && flag) {
        cmd.reset_stats = true;
    }
    return cmd;
}

std::string TelemetryServer::serialize_logs_json() {
    std::string out;
    out.reserve(2048);
    out += "{\"errors\":";
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%llu",
                  static_cast<unsigned long long>(AsyncLogger::instance().error_count()));
    out += buf;
    out += ",\"warnings\":";
    std::snprintf(buf, sizeof(buf), "%llu",
                  static_cast<unsigned long long>(AsyncLogger::instance().warn_count()));
    out += buf;
    out += ",\"logs\":";
    append_logs_array(out, AsyncLogger::kRecentRingCap);
    out += '}';
    return out;
}

std::string TelemetryServer::serialize_telemetry_json(
    const BookTelemetrySnapshot& book,
    const RiskTelemetrySnapshot& risk) {
    std::string out;
    out.reserve(6144);
    char buf[256];

    auto append_fmt = [&](const char* fmt, auto... args) {
        const int n = std::snprintf(buf, sizeof(buf), fmt, args...);
        if (n > 0) {
            out.append(buf, static_cast<std::size_t>(n));
        }
    };

    out += '{';
    append_fmt("\"timestamp_ns\":%llu,", static_cast<unsigned long long>(book.timestamp_ns));
    append_fmt("\"messages_processed\":%llu,", static_cast<unsigned long long>(book.messages_processed));
    append_fmt("\"seq_gaps\":%llu,", static_cast<unsigned long long>(book.seq_gaps));
    append_fmt("\"best_bid\":%.2f,", ticks_to_price(book.best_bid_ticks));
    append_fmt("\"best_ask\":%.2f,", ticks_to_price(book.best_ask_ticks));
    append_fmt("\"mid_price\":%.2f,", ticks_to_price(book.mid_price_ticks));
    append_fmt("\"reservation_price\":%.2f,", ticks_to_price(book.reservation_price_ticks));
    append_fmt("\"spread_ticks\":%lld,", static_cast<long long>(book.spread_ticks));
    append_fmt("\"mm_bid\":%.2f,", ticks_to_price(book.mm_bid_ticks));
    append_fmt("\"mm_ask\":%.2f,", ticks_to_price(book.mm_ask_ticks));
    append_fmt("\"mm_bid_size\":%u,", book.mm_bid_size);
    append_fmt("\"mm_ask_size\":%u,", book.mm_ask_size);
    append_fmt("\"inventory\":%lld,", static_cast<long long>(book.inventory));
    append_fmt("\"realized_pnl\":%.2f,", book.realized_pnl);
    append_fmt("\"unrealized_pnl\":%.2f,", book.unrealized_pnl);
    append_fmt("\"total_pnl\":%.2f,", book.total_pnl);
    append_fmt("\"volatility\":%.4f,", book.volatility);
    append_fmt("\"imbalance\":%.4f,", book.imbalance);
    append_fmt("\"active_orders\":%u,", book.active_orders);
    append_fmt("\"slab_used_orders\":%u,", book.slab_used_orders);
    append_fmt("\"slab_cap_orders\":%u,", book.slab_cap_orders);

    out += "\"latency\":{";
    append_fmt("\"p50_ns\":%llu,", static_cast<unsigned long long>(risk.p50_ns));
    append_fmt("\"p99_ns\":%llu,", static_cast<unsigned long long>(risk.p99_ns));
    append_fmt("\"p999_ns\":%llu,", static_cast<unsigned long long>(risk.p999_ns));
    append_fmt("\"min_ns\":%llu,", static_cast<unsigned long long>(risk.min_ns));
    append_fmt("\"max_ns\":%llu,", static_cast<unsigned long long>(risk.max_ns));
    append_fmt("\"msg_per_sec\":%llu", static_cast<unsigned long long>(risk.msg_per_sec));
    out += "},";

    out += "\"risk\":{";
    append_fmt("\"orders_accepted\":%llu,", static_cast<unsigned long long>(risk.orders_accepted));
    append_fmt("\"orders_rejected\":%llu", static_cast<unsigned long long>(risk.orders_rejected));
    out += "},";

    out += "\"queues\":{";
    append_fmt("\"feed_to_book_pct\":%.2f,", book.q_feed_to_book_pct);
    append_fmt("\"book_to_risk_pct\":%.2f,", book.q_book_to_risk_pct);
    append_fmt("\"risk_to_book_pct\":%.2f", risk.q_risk_to_book_pct);
    out += "},";

    out += "\"params\":{";
    append_fmt("\"gamma\":%.4f,", book.params.gamma);
    append_fmt("\"kappa\":%.4f,", book.params.kappa);
    append_fmt("\"base_spread_ticks\":%lld,", static_cast<long long>(book.params.base_spread_ticks));
    append_fmt("\"max_inventory\":%lld,", static_cast<long long>(book.params.max_inventory));
    append_fmt("\"max_order_size\":%u,", book.params.max_order_size);
    append_fmt("\"quote_size\":%u,", book.params.quote_size);
    append_fmt("\"max_orders_per_sec\":%u,", book.params.max_orders_per_sec);
    append_fmt("\"volatility_shock\":%s,", book.params.volatility_shock ? "true" : "false");
    append_fmt("\"feed_running\":%s", book.params.feed_running ? "true" : "false");
    out += "},";

    out += "\"bids\":[";
    for (uint8_t i = 0; i < book.bid_level_count; ++i) {
        if (i > 0) out += ',';
        const auto& lvl = book.bids[i];
        append_fmt("{\"price\":%.2f,\"volume\":%llu,\"orders\":%u,\"is_mm\":%s}",
                   ticks_to_price(lvl.price_ticks),
                   static_cast<unsigned long long>(lvl.volume),
                   lvl.order_count,
                   lvl.has_mm_quote ? "true" : "false");
    }
    out += "],";

    out += "\"asks\":[";
    for (uint8_t i = 0; i < book.ask_level_count; ++i) {
        if (i > 0) out += ',';
        const auto& lvl = book.asks[i];
        append_fmt("{\"price\":%.2f,\"volume\":%llu,\"orders\":%u,\"is_mm\":%s}",
                   ticks_to_price(lvl.price_ticks),
                   static_cast<unsigned long long>(lvl.volume),
                   lvl.order_count,
                   lvl.has_mm_quote ? "true" : "false");
    }
    out += "],";

    out += "\"audits\":[";
    bool first_audit = true;
    auto emit_audit = [&](const AuditEntry& a) {
        if (!first_audit) out += ',';
        first_audit = false;
        const char* kind_str = "FILL";
        if (a.kind == AuditKind::RiskReject) kind_str = "REJECT";
        else if (a.kind == AuditKind::SeqGap) kind_str = "SEQ_GAP";
        const char* side_str = (a.side == Side::Bid) ? "BUY" : "SELL";
        const char* reason_str = (a.kind == AuditKind::SeqGap)
                                     ? "SEQUENCE_GAP_DETECTED"
                                     : reject_reason_str(a.reject_reason);
        append_fmt("{\"ts\":%llu,\"id\":%llu,\"kind\":\"%s\",\"side\":\"%s\",\"price\":%.2f,\"qty\":%u,\"reason\":\"%s\"}",
                   static_cast<unsigned long long>(a.timestamp_ns),
                   static_cast<unsigned long long>(a.order_id),
                   kind_str,
                   side_str,
                   ticks_to_price(a.price_ticks),
                   a.quantity,
                   reason_str);
    };

    for (uint8_t i = 0; i < book.fill_count; ++i) {
        emit_audit(book.recent_fills[i]);
    }
    for (uint8_t i = 0; i < risk.reject_count; ++i) {
        emit_audit(risk.recent_rejects[i]);
    }
    out += "],";

    out += "\"logs\":";
    append_logs_array(out, 20);
    out += '}';
    return out;
}

void TelemetryServer::run_loop() {
    const SocketHandle listen_sock = static_cast<SocketHandle>(listen_sock_);
    std::vector<ClientConn> clients;
    BookTelemetrySnapshot latest_book{};
    RiskTelemetrySnapshot latest_risk{};
    std::string latest_json = serialize_telemetry_json(latest_book, latest_risk);
    uint64_t last_broadcast_ns = steady_now_ns();

    while (running_.load(std::memory_order_acquire)) {
        if (bridge_.poll_book) (void)bridge_.poll_book(latest_book);
        if (bridge_.poll_risk) (void)bridge_.poll_risk(latest_risk);

        const uint64_t now_ns = steady_now_ns();
        if (now_ns - last_broadcast_ns >= 35'000'000ULL) {
            last_broadcast_ns = now_ns;
            latest_json = serialize_telemetry_json(latest_book, latest_risk);
            if (!clients.empty()) {
                const auto ws_frame = encode_ws_frame(0x1, latest_json);
                for (auto& c : clients) {
                    if (c.is_websocket && !c.closed && c.tx_buf.size() < 262144) {
                        c.tx_buf.insert(c.tx_buf.end(), ws_frame.begin(), ws_frame.end());
                    }
                }
            }
        }

        std::vector<pollfd> pfds;
        pfds.reserve(1 + clients.size());
        pfds.push_back(pollfd{listen_sock, POLLIN, 0});
        for (const auto& c : clients) {
            short events = POLLIN;
            if (!c.tx_buf.empty()) {
                events |= POLLOUT;
            }
            pfds.push_back(pollfd{c.sock, events, 0});
        }

#ifdef _WIN32
        const int poll_rc = WSAPoll(pfds.data(), static_cast<ULONG>(pfds.size()), 15);
#else
        const int poll_rc = poll(pfds.data(), static_cast<nfds_t>(pfds.size()), 15);
#endif

        if (poll_rc > 0) {
            if (pfds[0].revents & POLLIN) {
                while (true) {
                    SocketHandle cs = ::accept(listen_sock, nullptr, nullptr);
                    if (cs == kInvalidSocket) {
                        break;
                    }
                    set_nonblocking(cs);
                    int nodelay = 1;
                    setsockopt(cs, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
                    ClientConn conn{};
                    conn.sock = cs;
                    clients.push_back(std::move(conn));
                }
            }

            for (std::size_t i = 0; i < clients.size() && (i + 1) < pfds.size(); ++i) {
                auto& c = clients[i];
                const short revents = pfds[i + 1].revents;

                if (revents & (POLLERR | POLLHUP | POLLNVAL)) {
                    c.closed = true;
                    continue;
                }

                if (revents & POLLIN) {
                    char tmp[4096];
                    while (true) {
                        const int n = ::recv(c.sock, tmp, sizeof(tmp), 0);
                        if (n > 0) {
                            c.rx_buf.append(tmp, static_cast<std::size_t>(n));
                            if (c.rx_buf.size() > 65536) {
                                NT_LOG_COLD(LogLevel::Warn, LogSection::TelemetryNet,
                                            "Client RX buffer exceeded 64KB; closing socket");
                                c.closed = true;
                                break;
                            }
                        } else if (n == 0) {
                            c.closed = true;
                            break;
                        } else {
                            break;
                        }
                    }

                    if (!c.closed && !c.is_websocket) {
                        const auto hdr_end = c.rx_buf.find("\r\n\r\n");
                        if (hdr_end != std::string::npos) {
                            const std::string headers = c.rx_buf.substr(0, hdr_end);
                            const std::string lower_hdr = to_lower_ascii(headers);

                            const auto line_end = headers.find("\r\n");
                            const std::string req_line = headers.substr(0, line_end);
                            std::istringstream rls(req_line);
                            std::string method, target;
                            rls >> method >> target;

                            std::size_t content_length = 0;
                            const auto cl_pos = lower_hdr.find("content-length:");
                            if (cl_pos != std::string::npos) {
                                content_length = static_cast<std::size_t>(
                                    std::strtoul(headers.c_str() + cl_pos + 15, nullptr, 10));
                            }

                            const std::size_t total_req_len = hdr_end + 4 + content_length;
                            if (c.rx_buf.size() >= total_req_len) {
                                const std::string body = c.rx_buf.substr(hdr_end + 4, content_length);
                                c.rx_buf.erase(0, total_req_len);

                                if (lower_hdr.find("upgrade: websocket") != std::string::npos) {
                                    const auto key_pos = lower_hdr.find("sec-websocket-key:");
                                    if (key_pos != std::string::npos) {
                                        const auto val_start = key_pos + 18;
                                        const auto val_end = headers.find("\r\n", val_start);
                                        const std::string ws_key = trim_ascii(
                                            headers.substr(val_start, val_end - val_start));
                                        const std::string accept_key = compute_ws_accept(ws_key);

                                        std::ostringstream hs;
                                        hs << "HTTP/1.1 101 Switching Protocols\r\n"
                                           << "Upgrade: websocket\r\n"
                                           << "Connection: Upgrade\r\n"
                                           << "Sec-WebSocket-Accept: " << accept_key << "\r\n\r\n";
                                        const std::string hs_str = hs.str();
                                        c.tx_buf.insert(c.tx_buf.end(), hs_str.begin(), hs_str.end());
                                        c.is_websocket = true;

                                        NT_LOG_COLD(LogLevel::Info, LogSection::TelemetryNet,
                                                    "WebSocket dashboard client connected (%zu active)",
                                                    clients.size());

                                        const auto init_frame = encode_ws_frame(0x1, latest_json);
                                        c.tx_buf.insert(c.tx_buf.end(), init_frame.begin(), init_frame.end());
                                    } else {
                                        NT_LOG_COLD(LogLevel::Warn, LogSection::TelemetryNet,
                                                    "WebSocket upgrade missing Sec-WebSocket-Key");
                                        queue_http_response(c, 400, "Bad Request", "application/json", "{\"error\":\"missing key\"}");
                                    }
                                } else if (method == "OPTIONS") {
                                    queue_http_response(c, 204, "No Content", "text/plain", "");
                                } else if (method == "GET" && target == "/api/health") {
                                    queue_http_response(c, 200, "OK", "application/json", "{\"status\":\"ok\",\"engine\":\"nanotick\"}");
                                } else if (method == "GET" && target == "/api/snapshot") {
                                    queue_http_response(c, 200, "OK", "application/json", latest_json);
                                } else if (method == "GET" && target == "/api/logs") {
                                    queue_http_response(c, 200, "OK", "application/json", serialize_logs_json());
                                } else if (method == "POST" && target == "/api/control") {
                                    const ControlCommand cmd = parse_control_json(body);
                                    if (bridge_.push_control) {
                                        bridge_.push_control(cmd);
                                    }
                                    queue_http_response(c, 200, "OK", "application/json", "{\"ok\":true}");
                                } else {
                                    NT_LOG_COLD(LogLevel::Warn, LogSection::TelemetryNet,
                                                "Unhandled HTTP route %s %s", method.c_str(), target.c_str());
                                    queue_http_response(c, 404, "Not Found", "application/json", "{\"error\":\"not found\"}");
                                }
                            }
                        }
                    }

                    while (!c.closed && c.is_websocket && c.rx_buf.size() >= 2) {
                        const uint8_t b0 = static_cast<uint8_t>(c.rx_buf[0]);
                        const uint8_t b1 = static_cast<uint8_t>(c.rx_buf[1]);
                        const uint8_t opcode = b0 & 0x0FU;
                        const bool masked = (b1 & 0x80U) != 0;
                        uint64_t payload_len = b1 & 0x7FU;
                        std::size_t hdr_len = 2;

                        if (payload_len == 126) {
                            if (c.rx_buf.size() < 4) break;
                            payload_len = (static_cast<uint64_t>(static_cast<uint8_t>(c.rx_buf[2])) << 8) |
                                          static_cast<uint64_t>(static_cast<uint8_t>(c.rx_buf[3]));
                            hdr_len = 4;
                        } else if (payload_len == 127) {
                            if (c.rx_buf.size() < 10) break;
                            payload_len = 0;
                            for (int k = 0; k < 8; ++k) {
                                payload_len = (payload_len << 8) |
                                              static_cast<uint8_t>(c.rx_buf[2 + k]);
                            }
                            hdr_len = 10;
                        }
                        if (masked) {
                            hdr_len += 4;
                        }
                        if (payload_len > 65536) {
                            NT_LOG_COLD(LogLevel::Warn, LogSection::TelemetryNet,
                                        "Oversized WS frame (%llu bytes); closing",
                                        static_cast<unsigned long long>(payload_len));
                            c.closed = true;
                            break;
                        }
                        if (c.rx_buf.size() < hdr_len + payload_len) {
                            break;
                        }

                        std::string payload(static_cast<std::size_t>(payload_len), '\0');
                        if (masked) {
                            const uint8_t mask[4] = {
                                static_cast<uint8_t>(c.rx_buf[hdr_len - 4]),
                                static_cast<uint8_t>(c.rx_buf[hdr_len - 3]),
                                static_cast<uint8_t>(c.rx_buf[hdr_len - 2]),
                                static_cast<uint8_t>(c.rx_buf[hdr_len - 1])
                            };
                            for (std::size_t k = 0; k < payload_len; ++k) {
                                payload[k] = static_cast<char>(
                                    static_cast<uint8_t>(c.rx_buf[hdr_len + k]) ^ mask[k & 3]);
                            }
                        } else {
                            std::memcpy(payload.data(), c.rx_buf.data() + hdr_len, static_cast<std::size_t>(payload_len));
                        }
                        c.rx_buf.erase(0, hdr_len + static_cast<std::size_t>(payload_len));

                        if (opcode == 0x8) {
                            c.closed = true;
                        } else if (opcode == 0x9) {
                            const auto pong = encode_ws_frame(0xA, payload);
                            c.tx_buf.insert(c.tx_buf.end(), pong.begin(), pong.end());
                        } else if (opcode == 0x1) {
                            const ControlCommand cmd = parse_control_json(payload);
                            if (bridge_.push_control) {
                                bridge_.push_control(cmd);
                            }
                        }
                    }
                }

                if (!c.closed && !c.tx_buf.empty() && (revents & POLLOUT)) {
                    const int sent = ::send(
                        c.sock,
                        reinterpret_cast<const char*>(c.tx_buf.data()),
                        static_cast<int>(c.tx_buf.size()),
                        0);
                    if (sent > 0) {
                        c.tx_buf.erase(c.tx_buf.begin(), c.tx_buf.begin() + sent);
                    }
                    if (!c.is_websocket && c.tx_buf.empty()) {
                        c.closed = true;
                    }
                }
            }
        }

        for (auto it = clients.begin(); it != clients.end();) {
            if (it->closed) {
                if (it->is_websocket) {
                    NT_LOG_COLD(LogLevel::Info, LogSection::TelemetryNet,
                                "WebSocket dashboard client disconnected");
                }
                close_socket(it->sock);
                it = clients.erase(it);
            } else {
                ++it;
            }
        }
    }

    for (auto& c : clients) {
        close_socket(c.sock);
    }
}

} // namespace nanotick
