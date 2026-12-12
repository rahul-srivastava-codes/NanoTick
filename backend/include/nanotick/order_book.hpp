#pragma once

#include "nanotick/flat_hash_map.hpp"
#include "nanotick/slab_allocator.hpp"
#include "nanotick/types.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>

namespace nanotick {

struct FillRecord {
    uint64_t resting_order_id{0};
    uint64_t aggressor_order_id{0};
    int64_t  price_ticks{0};
    uint32_t quantity{0};
    Side     resting_side{Side::Bid};
    bool     resting_is_mm{false};
    bool     aggressor_is_mm{false};
};

struct PriceLevel;

struct OrderNode {
    uint64_t    order_id{0};
    int64_t     price_ticks{0};
    uint32_t    qty{0};
    Side        side{Side::Bid};
    bool        is_mm_order{false};
    PriceLevel* level{nullptr};
    OrderNode*  prev{nullptr};
    OrderNode*  next{nullptr};
};

struct PriceLevel {
    int64_t     price_ticks{0};
    uint64_t    total_volume{0};
    uint32_t    order_count{0};
    uint32_t    mm_order_count{0};
    OrderNode*  head{nullptr};
    OrderNode*  tail{nullptr};
    PriceLevel* prev{nullptr};
    PriceLevel* next{nullptr};
};

/**
 * @brief Slab-allocated Price-Time Priority Limit Order Book.
 *
 * All OrderNode and PriceLevel instances are pre-allocated at startup via
 * SlabAllocator. Order IDs and active PriceLevels are indexed in O(1) via
 * fixed-capacity open-addressing FlatHashMaps. Zero heap allocations occur
 * during order entry, modification, cancellation, or matching.
 */
template <std::size_t MaxOrders = 65536, std::size_t MaxLevels = 16384>
class OrderBook {
    static_assert((MaxOrders & (MaxOrders - 1)) == 0, "MaxOrders must be power of 2");
    static_assert((MaxLevels & (MaxLevels - 1)) == 0, "MaxLevels must be power of 2");

public:
    static constexpr std::size_t kMaxFillsPerOp = 64;

    struct MatchResult {
        uint32_t executed_qty{0};
        uint32_t remaining_qty{0};
        uint8_t  fill_count{0};
        bool     accepted{false};
        bool     slab_exhausted{false};
        std::array<FillRecord, kMaxFillsPerOp> fills{};
    };

    OrderBook() = default;

    void clear() noexcept {
        order_slab_.reset();
        level_slab_.reset();
        orders_map_.clear();
        bid_levels_map_.clear();
        ask_levels_map_.clear();
        best_bid_ = nullptr;
        best_ask_ = nullptr;
        last_trade_ticks_ = 0;
    }

    [[nodiscard]] MatchResult add_limit_order(uint64_t order_id,
                                              Side side,
                                              int64_t price_ticks,
                                              uint32_t qty,
                                              bool is_mm_order = false) noexcept {
        MatchResult res{};
        if (qty == 0 || price_ticks <= 0 || orders_map_.find(order_id) != nullptr) {
            return res;
        }
        res.accepted = true;
        uint32_t remaining = qty;

        // Match against opposite side while crossing
        match_incoming(order_id, side, price_ticks, true, is_mm_order, remaining, res);

        if (remaining > 0) {
            OrderNode* node = order_slab_.allocate();
            if (node != nullptr) {
                PriceLevel* lvl = get_or_create_level(side, price_ticks);
                if (lvl != nullptr) {
                    node->order_id = order_id;
                    node->price_ticks = price_ticks;
                    node->qty = remaining;
                    node->side = side;
                    node->is_mm_order = is_mm_order;
                    node->level = lvl;
                    node->prev = nullptr;
                    node->next = nullptr;

                    if (orders_map_.insert(order_id, node)) {
                        append_order_to_level(lvl, node);
                    } else {
                        res.slab_exhausted = true;
                        if (lvl->order_count == 0) {
                            remove_empty_level(side, lvl);
                        }
                        order_slab_.deallocate(node);
                    }
                } else {
                    res.slab_exhausted = true;
                    order_slab_.deallocate(node);
                }
            } else {
                res.slab_exhausted = true;
            }
        }
        res.remaining_qty = remaining;
        return res;
    }

    [[nodiscard]] MatchResult add_market_order(uint64_t order_id,
                                               Side side,
                                               uint32_t qty,
                                               bool is_mm_order = false) noexcept {
        MatchResult res{};
        if (qty == 0) {
            return res;
        }
        res.accepted = true;
        uint32_t remaining = qty;
        match_incoming(order_id, side, 0, false, is_mm_order, remaining, res);
        res.remaining_qty = remaining;
        return res;
    }

    bool cancel_order(uint64_t order_id) noexcept {
        OrderNode** found = orders_map_.find(order_id);
        if (found == nullptr) {
            return false;
        }
        OrderNode* node = *found;
        PriceLevel* lvl = node->level;
        const Side side = node->side;

        unlink_order_from_level(lvl, node);
        orders_map_.erase(order_id);
        order_slab_.deallocate(node);

        if (lvl->order_count == 0) {
            remove_empty_level(side, lvl);
        }
        return true;
    }

    [[nodiscard]] MatchResult modify_order(uint64_t order_id,
                                           int64_t new_price_ticks,
                                           uint32_t new_qty) noexcept {
        MatchResult res{};
        OrderNode** found = orders_map_.find(order_id);
        if (found == nullptr) {
            return res;
        }
        if (new_price_ticks <= 0) {
            return res;
        }
        if (new_qty == 0) {
            res.accepted = cancel_order(order_id);
            return res;
        }

        OrderNode* node = *found;
        // Price unchanged and quantity decreased/unchanged -> preserve FIFO time priority
        if (node->price_ticks == new_price_ticks && new_qty <= node->qty) {
            const uint32_t delta = node->qty - new_qty;
            node->qty = new_qty;
            node->level->total_volume -= delta;
            res.accepted = true;
            res.remaining_qty = new_qty;
            return res;
        }

        const Side side = node->side;
        const bool is_mm = node->is_mm_order;
        cancel_order(order_id);
        return add_limit_order(order_id, side, new_price_ticks, new_qty, is_mm);
    }

    [[nodiscard]] const OrderNode* find_order(uint64_t order_id) const noexcept {
        OrderNode* const* found = orders_map_.find(order_id);
        return found ? *found : nullptr;
    }

    [[nodiscard]] int64_t best_bid_ticks() const noexcept {
        return best_bid_ ? best_bid_->price_ticks : 0;
    }

    [[nodiscard]] int64_t best_ask_ticks() const noexcept {
        return best_ask_ ? best_ask_->price_ticks : 0;
    }

    [[nodiscard]] uint64_t best_bid_volume() const noexcept {
        return best_bid_ ? best_bid_->total_volume : 0;
    }

    [[nodiscard]] uint64_t best_ask_volume() const noexcept {
        return best_ask_ ? best_ask_->total_volume : 0;
    }

    [[nodiscard]] int64_t mid_price_ticks() const noexcept {
        if (best_bid_ && best_ask_) {
            return (best_bid_->price_ticks + best_ask_->price_ticks) / 2;
        }
        if (best_bid_) return best_bid_->price_ticks;
        if (best_ask_) return best_ask_->price_ticks;
        return last_trade_ticks_;
    }

    [[nodiscard]] int64_t spread_ticks() const noexcept {
        if (best_bid_ && best_ask_) {
            return best_ask_->price_ticks - best_bid_->price_ticks;
        }
        return 0;
    }

    [[nodiscard]] int64_t last_trade_ticks() const noexcept {
        return last_trade_ticks_;
    }

    [[nodiscard]] double top_imbalance(std::size_t depth = 3) const noexcept {
        uint64_t bid_vol = 0;
        uint64_t ask_vol = 0;
        const PriceLevel* b = best_bid_;
        for (std::size_t i = 0; i < depth && b != nullptr; ++i, b = b->next) {
            bid_vol += b->total_volume;
        }
        const PriceLevel* a = best_ask_;
        for (std::size_t i = 0; i < depth && a != nullptr; ++i, a = a->next) {
            ask_vol += a->total_volume;
        }
        const uint64_t total = bid_vol + ask_vol;
        if (total == 0) {
            return 0.0;
        }
        return static_cast<double>(static_cast<int64_t>(bid_vol) - static_cast<int64_t>(ask_vol)) /
               static_cast<double>(total);
    }

    void snapshot_l2(std::array<L2Level, kMaxL2Levels>& bids_out,
                     uint8_t& bid_count,
                     std::array<L2Level, kMaxL2Levels>& asks_out,
                     uint8_t& ask_count) const noexcept {
        bid_count = 0;
        const PriceLevel* b = best_bid_;
        while (b != nullptr && bid_count < kMaxL2Levels) {
            bids_out[bid_count++] = L2Level{
                b->price_ticks,
                b->total_volume,
                b->order_count,
                b->mm_order_count > 0
            };
            b = b->next;
        }

        ask_count = 0;
        const PriceLevel* a = best_ask_;
        while (a != nullptr && ask_count < kMaxL2Levels) {
            asks_out[ask_count++] = L2Level{
                a->price_ticks,
                a->total_volume,
                a->order_count,
                a->mm_order_count > 0
            };
            a = a->next;
        }
    }

    [[nodiscard]] std::size_t active_order_count() const noexcept { return orders_map_.size(); }
    [[nodiscard]] std::size_t slab_used_orders() const noexcept { return order_slab_.used_count(); }
    [[nodiscard]] static constexpr std::size_t slab_capacity_orders() noexcept { return MaxOrders; }

private:
    void match_incoming(uint64_t aggressor_id,
                        Side aggressor_side,
                        int64_t limit_price,
                        bool has_limit,
                        bool aggressor_is_mm,
                        uint32_t& remaining,
                        MatchResult& res) noexcept {
        PriceLevel*& opp_best = (aggressor_side == Side::Bid) ? best_ask_ : best_bid_;
        const Side opp_side = (aggressor_side == Side::Bid) ? Side::Ask : Side::Bid;

        while (remaining > 0 && opp_best != nullptr) {
            if (has_limit) {
                if (aggressor_side == Side::Bid && limit_price < opp_best->price_ticks) {
                    break;
                }
                if (aggressor_side == Side::Ask && limit_price > opp_best->price_ticks) {
                    break;
                }
            }

            PriceLevel* lvl = opp_best;
            while (remaining > 0 && lvl->head != nullptr) {
                OrderNode* resting = lvl->head;
                const uint32_t fill_qty = std::min(remaining, resting->qty);

                remaining -= fill_qty;
                res.executed_qty += fill_qty;
                last_trade_ticks_ = lvl->price_ticks;

                if (res.fill_count < kMaxFillsPerOp) {
                    res.fills[res.fill_count++] = FillRecord{
                        resting->order_id,
                        aggressor_id,
                        lvl->price_ticks,
                        fill_qty,
                        resting->side,
                        resting->is_mm_order,
                        aggressor_is_mm
                    };
                }

                resting->qty -= fill_qty;
                lvl->total_volume -= fill_qty;

                if (resting->qty == 0) {
                    unlink_order_from_level(lvl, resting);
                    orders_map_.erase(resting->order_id);
                    order_slab_.deallocate(resting);
                }
            }

            if (lvl->order_count == 0) {
                remove_empty_level(opp_side, lvl);
            }
        }
    }

    [[nodiscard]] PriceLevel* get_or_create_level(Side side, int64_t price_ticks) noexcept {
        auto& lvl_map = (side == Side::Bid) ? bid_levels_map_ : ask_levels_map_;
        if (PriceLevel** existing = lvl_map.find(price_ticks)) {
            return *existing;
        }

        PriceLevel* lvl = level_slab_.allocate();
        if (lvl == nullptr) {
            return nullptr;
        }
        lvl->price_ticks = price_ticks;
        lvl->total_volume = 0;
        lvl->order_count = 0;
        lvl->mm_order_count = 0;
        lvl->head = nullptr;
        lvl->tail = nullptr;
        lvl->prev = nullptr;
        lvl->next = nullptr;

        if (!lvl_map.insert(price_ticks, lvl)) {
            level_slab_.deallocate(lvl);
            return nullptr;
        }

        insert_level_sorted(side, lvl);
        return lvl;
    }

    void insert_level_sorted(Side side, PriceLevel* lvl) noexcept {
        PriceLevel*& best = (side == Side::Bid) ? best_bid_ : best_ask_;
        if (best == nullptr) {
            best = lvl;
            return;
        }

        // Bids sorted descending (highest price at head); Asks sorted ascending (lowest at head)
        auto comes_before = [side](int64_t a, int64_t b) noexcept {
            return (side == Side::Bid) ? (a > b) : (a < b);
        };

        if (comes_before(lvl->price_ticks, best->price_ticks)) {
            lvl->next = best;
            best->prev = lvl;
            best = lvl;
            return;
        }

        PriceLevel* cur = best;
        while (cur->next != nullptr && comes_before(cur->next->price_ticks, lvl->price_ticks)) {
            cur = cur->next;
        }
        lvl->next = cur->next;
        lvl->prev = cur;
        if (cur->next != nullptr) {
            cur->next->prev = lvl;
        }
        cur->next = lvl;
    }

    void remove_empty_level(Side side, PriceLevel* lvl) noexcept {
        auto& lvl_map = (side == Side::Bid) ? bid_levels_map_ : ask_levels_map_;
        PriceLevel*& best = (side == Side::Bid) ? best_bid_ : best_ask_;

        if (lvl->prev != nullptr) {
            lvl->prev->next = lvl->next;
        } else {
            best = lvl->next;
        }
        if (lvl->next != nullptr) {
            lvl->next->prev = lvl->prev;
        }

        lvl_map.erase(lvl->price_ticks);
        level_slab_.deallocate(lvl);
    }

    static void append_order_to_level(PriceLevel* lvl, OrderNode* node) noexcept {
        node->prev = lvl->tail;
        node->next = nullptr;
        if (lvl->tail != nullptr) {
            lvl->tail->next = node;
        } else {
            lvl->head = node;
        }
        lvl->tail = node;
        lvl->total_volume += node->qty;
        ++lvl->order_count;
        if (node->is_mm_order) {
            ++lvl->mm_order_count;
        }
    }

    static void unlink_order_from_level(PriceLevel* lvl, OrderNode* node) noexcept {
        if (node->prev != nullptr) {
            node->prev->next = node->next;
        } else {
            lvl->head = node->next;
        }
        if (node->next != nullptr) {
            node->next->prev = node->prev;
        } else {
            lvl->tail = node->prev;
        }
        lvl->total_volume -= node->qty;
        --lvl->order_count;
        if (node->is_mm_order && lvl->mm_order_count > 0) {
            --lvl->mm_order_count;
        }
        node->prev = nullptr;
        node->next = nullptr;
        node->level = nullptr;
    }

    SlabAllocator<OrderNode, MaxOrders>        order_slab_{};
    SlabAllocator<PriceLevel, MaxLevels>       level_slab_{};
    FlatHashMap<uint64_t, OrderNode*, MaxOrders * 2> orders_map_{};
    FlatHashMap<int64_t, PriceLevel*, MaxLevels * 2> bid_levels_map_{};
    FlatHashMap<int64_t, PriceLevel*, MaxLevels * 2> ask_levels_map_{};
    PriceLevel* best_bid_{nullptr};
    PriceLevel* best_ask_{nullptr};
    int64_t     last_trade_ticks_{0};
};

} // namespace nanotick
