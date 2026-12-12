#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <type_traits>

namespace nanotick {

/**
 * @brief Fixed-capacity open-addressing hash map with backward-shift deletion.
 *
 * Designed for O(1) order_id and price_level lookups on the hot path with zero
 * heap allocations after initialization and zero tombstone degradation across
 * millions of insert/erase cycles.
 */
template <typename Key, typename Value, std::size_t CapacityPow2>
class FlatHashMap {
    static_assert(CapacityPow2 >= 16 && (CapacityPow2 & (CapacityPow2 - 1)) == 0,
                  "CapacityPow2 must be a power of 2 >= 16");
    static_assert(std::is_integral_v<Key>, "FlatHashMap requires integral Key");

    struct Bucket {
        Key     key{};
        Value   value{};
        bool    occupied{false};
    };

public:
    FlatHashMap()
        : buckets_(std::make_unique<Bucket[]>(CapacityPow2)) {}

    FlatHashMap(const FlatHashMap&) = delete;
    FlatHashMap& operator=(const FlatHashMap&) = delete;

    void clear() noexcept {
        for (std::size_t i = 0; i < CapacityPow2; ++i) {
            buckets_[i].occupied = false;
        }
        size_ = 0;
    }

    [[nodiscard]] bool insert(Key key, const Value& value) noexcept {
        if (size_ * 10 >= CapacityPow2 * 7) {
            // Keep max load factor <= 70% for O(1) probe lengths
            // Still allow insert if key already exists.
            if (find(key) == nullptr) {
                return false;
            }
        }
        std::size_t idx = hash_key(key) & kMask;
        while (buckets_[idx].occupied) {
            if (buckets_[idx].key == key) {
                buckets_[idx].value = value;
                return true;
            }
            idx = (idx + 1) & kMask;
        }
        buckets_[idx].key = key;
        buckets_[idx].value = value;
        buckets_[idx].occupied = true;
        ++size_;
        return true;
    }

    [[nodiscard]] Value* find(Key key) noexcept {
        std::size_t idx = hash_key(key) & kMask;
        for (std::size_t probe = 0; probe < CapacityPow2; ++probe) {
            if (!buckets_[idx].occupied) {
                return nullptr;
            }
            if (buckets_[idx].key == key) {
                return &buckets_[idx].value;
            }
            idx = (idx + 1) & kMask;
        }
        return nullptr;
    }

    [[nodiscard]] const Value* find(Key key) const noexcept {
        std::size_t idx = hash_key(key) & kMask;
        for (std::size_t probe = 0; probe < CapacityPow2; ++probe) {
            if (!buckets_[idx].occupied) {
                return nullptr;
            }
            if (buckets_[idx].key == key) {
                return &buckets_[idx].value;
            }
            idx = (idx + 1) & kMask;
        }
        return nullptr;
    }

    /**
     * @brief Erases key using backward-shift deletion so no tombstones accumulate.
     */
    bool erase(Key key) noexcept {
        std::size_t idx = hash_key(key) & kMask;
        std::size_t probe = 0;
        while (probe < CapacityPow2 && buckets_[idx].occupied) {
            if (buckets_[idx].key == key) {
                break;
            }
            idx = (idx + 1) & kMask;
            ++probe;
        }
        if (probe == CapacityPow2 || !buckets_[idx].occupied) {
            return false;
        }

        // Backward shift subsequent elements whose ideal slot permits moving into hole
        std::size_t hole = idx;
        std::size_t cur = (hole + 1) & kMask;
        while (buckets_[cur].occupied) {
            const std::size_t ideal = hash_key(buckets_[cur].key) & kMask;
            // Distance from ideal to hole vs ideal to cur along circular buffer
            const std::size_t dist_hole = (hole - ideal) & kMask;
            const std::size_t dist_cur  = (cur  - ideal) & kMask;
            if (dist_hole < dist_cur) {
                buckets_[hole] = buckets_[cur];
                hole = cur;
            }
            cur = (cur + 1) & kMask;
        }
        buckets_[hole].occupied = false;
        --size_;
        return true;
    }

    [[nodiscard]] std::size_t size() const noexcept { return size_; }
    [[nodiscard]] static constexpr std::size_t capacity() noexcept { return CapacityPow2; }

private:
    static constexpr std::size_t kMask = CapacityPow2 - 1;

    [[nodiscard]] static std::size_t hash_key(Key k) noexcept {
        // SplitMix64 avalanche mixer
        uint64_t x = static_cast<uint64_t>(k);
        x += 0x9e3779b97f4a7c15ULL;
        x = (x ^ (x >> 30)) * 0xbf58476d1ce4e5b9ULL;
        x = (x ^ (x >> 27)) * 0x94d049bb133111ebULL;
        x = x ^ (x >> 31);
        return static_cast<std::size_t>(x);
    }

    std::unique_ptr<Bucket[]> buckets_;
    std::size_t size_{0};
};

} // namespace nanotick
