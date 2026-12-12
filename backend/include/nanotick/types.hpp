#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace nanotick {

inline constexpr uint32_t kWireMagic = 0x4E54434BU; // 'NTCK'
inline constexpr double kTickSize = 0.01;           // 1 tick = $0.01
inline constexpr std::size_t kMaxL2Levels = 12;
inline constexpr std::size_t kMaxAuditEntries = 16;

constexpr double ticks_to_price(int64_t ticks) noexcept {
    return static_cast<double>(ticks) * kTickSize;
}

constexpr int64_t price_to_ticks(double price) noexcept {
    return static_cast<int64_t>(price >= 0.0 ? (price / kTickSize + 0.5)
                                             : (price / kTickSize - 0.5));
}

enum class Side : uint8_t {
    Bid = 0,
    Ask = 1
};

enum class EventType : uint8_t {
    Add = 1,
    Modify = 2,
    Cancel = 3,
    Trade = 4
};

enum class OrderType : uint8_t {
    Limit = 0,
    Market = 1
};

enum class RejectReason : uint8_t {
    None = 0,
    MaxPositionExceeded = 1,
    MaxOrderSizeExceeded = 2,
    RateLimitExceeded = 3,
    InvalidPriceOrQty = 4,
    EnginePaused = 5
};

enum class AuditKind : uint8_t {
    Fill = 1,
    RiskReject = 2,
    SeqGap = 3
};

inline constexpr const char* reject_reason_str(RejectReason r) noexcept {
    switch (r) {
        case RejectReason::None:                 return "NONE";
        case RejectReason::MaxPositionExceeded:  return "MAX_POSITION_EXCEEDED";
        case RejectReason::MaxOrderSizeExceeded: return "MAX_ORDER_SIZE_EXCEEDED";
        case RejectReason::RateLimitExceeded:    return "RATE_LIMIT_EXCEEDED";
        case RejectReason::InvalidPriceOrQty:    return "INVALID_PRICE_OR_QTY";
        case RejectReason::EnginePaused:         return "ENGINE_PAUSED";
    }
    return "UNKNOWN";
}

#pragma pack(push, 1)
/**
 * @brief Packed zero-copy binary market data event emitted by the simulated exchange.
 * Exactly 44 bytes; decoded with std::bit_cast without heap allocations or UB.
 */
struct WireMarketEvent {
    uint32_t magic;
    uint64_t seq_num;
    uint64_t exchange_ts_ns;
    uint64_t order_id;
    int64_t  price_ticks;
    uint32_t quantity;
    uint8_t  event_type;
    uint8_t  side;
    uint8_t  order_type;
    uint8_t  reserved;
};
#pragma pack(pop)

static_assert(sizeof(WireMarketEvent) == 44, "WireMarketEvent must be 44 bytes packed");
static_assert(std::is_trivially_copyable_v<WireMarketEvent>);

using WirePacket = std::array<std::byte, sizeof(WireMarketEvent)>;

/**
 * @brief Internal normalized event pushed from Feed Thread -> Book & Strategy Thread.
 */
struct MarketEvent {
    uint64_t  seq_num{0};
    uint64_t  exchange_ts_ns{0};
    uint64_t  ingress_tsc{0};
    uint64_t  order_id{0};
    int64_t   price_ticks{0};
    uint32_t  quantity{0};
    EventType event_type{EventType::Add};
    Side      side{Side::Bid};
    OrderType order_type{OrderType::Limit};
    bool      seq_gap_detected{false};
};

/**
 * @brief Live-tunable strategy & risk parameters controlled from the UI.
 */
struct StrategyParams {
    double   gamma{0.08};               // Avellaneda-Stoikov risk aversion
    double   kappa{1.5};                // Order book liquidity / intensity parameter
    double   time_horizon{1.0};         // Normalized trading horizon (tau)
    int64_t  base_spread_ticks{4};      // Minimum quoted spread in ticks
    int64_t  max_inventory{200};        // Max absolute net inventory position
    uint32_t max_order_size{50};        // Max single order quantity
    uint32_t quote_size{15};            // Default market-maker quote size per side
    uint32_t max_orders_per_sec{50000}; // Pre-trade rate limit
    bool     volatility_shock{false};   // Multiplies GBM sigma & widens spread
    bool     feed_running{true};        // Start / Pause simulated exchange feed
};

/**
 * @brief Quote intent emitted by Strategy -> Risk & Order Gateway Thread.
 */
struct QuoteIntent {
    uint64_t       ingress_tsc{0};
    uint64_t       seq_num{0};
    int64_t        bid_price_ticks{0};
    int64_t        ask_price_ticks{0};
    uint32_t       bid_size{0};
    uint32_t       ask_size{0};
    int64_t        reservation_price_ticks{0};
    int64_t        mid_price_ticks{0};
    double         volatility{0.0};
    int64_t        inventory{0};
    StrategyParams params{};
};

/**
 * @brief Approved market-maker quote command sent back from Risk Gateway -> OrderBook Thread.
 */
struct ApprovedQuotes {
    uint64_t seq_num{0};
    int64_t  bid_price_ticks{0};
    int64_t  ask_price_ticks{0};
    uint32_t bid_size{0};
    uint32_t ask_size{0};
    bool     bid_approved{false};
    bool     ask_approved{false};
};

/**
 * @brief L2 price level snapshot for telemetry serialization.
 */
struct L2Level {
    int64_t  price_ticks{0};
    uint64_t volume{0};
    uint32_t order_count{0};
    bool     has_mm_quote{false};
};

/**
 * @brief Fixed-size audit event (fill or pre-trade risk rejection) with zero std::string.
 */
struct AuditEntry {
    uint64_t     timestamp_ns{0};
    uint64_t     order_id{0};
    int64_t      price_ticks{0};
    uint32_t     quantity{0};
    Side         side{Side::Bid};
    AuditKind    kind{AuditKind::Fill};
    RejectReason reject_reason{RejectReason::None};
};

/**
 * @brief Control command sent from Async Telemetry/WebSocket Thread -> Engine.
 */
struct ControlCommand {
    bool has_gamma{false};
    double gamma{0.08};

    bool has_kappa{false};
    double kappa{1.5};

    bool has_base_spread{false};
    int64_t base_spread_ticks{4};

    bool has_max_inventory{false};
    int64_t max_inventory{200};

    bool has_max_order_size{false};
    uint32_t max_order_size{50};

    bool has_quote_size{false};
    uint32_t quote_size{15};

    bool has_max_orders_per_sec{false};
    uint32_t max_orders_per_sec{50000};

    bool has_volatility_shock{false};
    bool volatility_shock{false};

    bool has_feed_running{false};
    bool feed_running{true};

    bool inject_seq_gap{false};
    bool reset_stats{false};
};

/**
 * @brief Lock-free POD telemetry snapshot from Book/Strategy Thread -> Telemetry Thread.
 */
struct BookTelemetrySnapshot {
    uint64_t timestamp_ns{0};
    uint64_t messages_processed{0};
    uint64_t seq_gaps{0};
    int64_t  best_bid_ticks{0};
    int64_t  best_ask_ticks{0};
    int64_t  mid_price_ticks{0};
    int64_t  reservation_price_ticks{0};
    int64_t  spread_ticks{0};
    int64_t  mm_bid_ticks{0};
    int64_t  mm_ask_ticks{0};
    uint32_t mm_bid_size{0};
    uint32_t mm_ask_size{0};
    int64_t  inventory{0};
    double   realized_pnl{0.0};
    double   unrealized_pnl{0.0};
    double   total_pnl{0.0};
    double   volatility{0.0};
    double   imbalance{0.0};
    uint32_t active_orders{0};
    uint32_t slab_used_orders{0};
    uint32_t slab_cap_orders{0};
    double   q_feed_to_book_pct{0.0};
    double   q_book_to_risk_pct{0.0};
    std::array<L2Level, kMaxL2Levels> bids{};
    std::array<L2Level, kMaxL2Levels> asks{};
    uint8_t  bid_level_count{0};
    uint8_t  ask_level_count{0};
    StrategyParams params{};
    std::array<AuditEntry, kMaxAuditEntries> recent_fills{};
    uint8_t  fill_count{0};
};

/**
 * @brief Lock-free POD telemetry snapshot from Risk & Gateway Thread -> Telemetry Thread.
 */
struct RiskTelemetrySnapshot {
    uint64_t timestamp_ns{0};
    uint64_t p50_ns{0};
    uint64_t p99_ns{0};
    uint64_t p999_ns{0};
    uint64_t min_ns{0};
    uint64_t max_ns{0};
    uint64_t msg_per_sec{0};
    uint64_t orders_accepted{0};
    uint64_t orders_rejected{0};
    double   q_risk_to_book_pct{0.0};
    std::array<AuditEntry, kMaxAuditEntries> recent_rejects{};
    uint8_t  reject_count{0};
};

} // namespace nanotick
